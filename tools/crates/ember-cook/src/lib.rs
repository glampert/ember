// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lib.rs
// Brief: ember-cook's library (D-68): a package manifest cooked into an `.epk`. Each asset is
//        cooked (json, blob, texture) into one entry or more, its storage decided (ember-pack),
//        cached by content, and packed in the manifest's order, which is the order the game
//        reads them.
//
//   {
//     "root": "../assets",                    // optional: asset paths are relative to it
//     "assets": [                             // the manifest's order is the package's
//       { "path": "config.json", "type": "json" },
//       { "path": "fonts/ter-u16b.bdf", "type": "blob", "compress": "auto" },
//       { "path": "walls/bricks.png", "type": "texture",
//         "options": { "format": "indexed8", "mips": true, "size": 256 } },
//       { "path": "bricks.emat", "type": "material",
//         "options": { "color": "bricks/Color.jpg", "normal": "bricks/NormalGL.jpg", "size": 512 } },
//       { "path": "bricks.edis", "type": "displacement",
//         "options": { "height": "bricks/Displacement.jpg", "depth": 0.06, "edge_fade": 0.0625 } }
//     ]
//   }
//
// A texture larger than 32 x 32 also makes `<path>#fallback` (its small levels), packed right
// after it. Options are the kind's own; a kind without options refuses any. A material's or a
// displacement's path is only its name: its sources are the maps its options name.
//
// The cache (`--cache`) holds each asset's entries as stored, keyed by FNV-1a 64 of the cooker's
// version, every cooked format's version and layout hash (so a format change misses by itself),
// the asset's type, options and path, and its input's bytes: a hit skips cooking and deflating. A key collision would reuse the wrong bytes; at 64 bits that needs billions of
// distinct inputs.
// ================================================================================================

use anyhow::{Context, Result, bail, ensure};
use ember_formats::asset_id::asset_id;
use ember_formats::common::{AssetId, AssetType, FileHeader};
use ember_formats::hash::{FNV1A64_BASIS, fnv1a64_byte};
use ember_formats::layout::CppLayout;
use ember_formats::package::Compression;
use ember_formats::raw::{BlobHeader, JsonHeader};
use ember_pack::{CompressionPolicy, PackageBuilder, Prepared, prepare};
use ember_tex::texture::{FormatChoice, TextureOptions};
use rayon::prelude::*;
use serde::Deserialize;
use std::fs;
use std::path::{Path, PathBuf};

/// Part of every cache key: a cooker change that alters output bumps it, so old entries miss. A
/// format's own change needs no bump: the formats' stamps are in the key too.
const COOKER_VERSION: u32 = 2;

#[derive(Deserialize, Debug, Clone, Copy, PartialEq, Eq)]
#[serde(rename_all = "lowercase")]
pub enum Kind {
    Json,
    Blob,
    Texture,
    Material,
    Displacement,
}

/// A material's options: its two maps (paths under the manifest's root) and their size.
#[derive(Deserialize, Debug, Clone)]
#[serde(deny_unknown_fields)]
struct MaterialSpec {
    color: String,
    normal: String,
    #[serde(default = "default_surface_size")]
    size: usize,
}

/// A displacement's options: its height map, the relief's size, the depth its normals are made
/// at, and the share of the side its heights fade over (ember-tex displacement's defaults).
#[derive(Deserialize, Debug, Clone)]
#[serde(deny_unknown_fields)]
struct DisplacementSpec {
    height: String,
    #[serde(default = "default_surface_size")]
    size: usize,
    #[serde(default = "default_depth")]
    depth: f64,
    #[serde(default = "default_edge_fade")]
    edge_fade: f64,
}

fn default_surface_size() -> usize {
    512
}

fn default_depth() -> f64 {
    0.06
}

fn default_edge_fade() -> f64 {
    0.0625
}

/// A texture's options (`"options": { ... }` in its manifest entry).
#[derive(Deserialize, Debug, Clone, Default)]
#[serde(deny_unknown_fields)]
struct TextureSpec {
    /// auto, indexed8, indexed4, rgba32 or rgba5551.
    format: Option<String>,
    mips: Option<bool>,
    size: Option<usize>,
}

impl TextureSpec {
    fn options(&self) -> Result<TextureOptions> {
        let defaults = TextureOptions::default();
        Ok(TextureOptions {
            format: match &self.format {
                Some(text) => FormatChoice::parse(text)?,
                None => defaults.format,
            },
            mips: self.mips.unwrap_or(defaults.mips),
            size: self.size,
        })
    }
}

#[derive(Deserialize, Debug, Clone, Copy, PartialEq, Eq, Default)]
#[serde(rename_all = "lowercase")]
pub enum Compress {
    #[default]
    Auto,
    Never,
    Always,
}

impl Compress {
    fn policy(self) -> CompressionPolicy {
        match self {
            Compress::Auto => CompressionPolicy::Auto,
            Compress::Never => CompressionPolicy::Never,
            Compress::Always => CompressionPolicy::Always,
        }
    }
}

#[derive(Deserialize, Debug, Clone)]
#[serde(deny_unknown_fields)]
pub struct AssetSpec {
    pub path: String,
    #[serde(rename = "type")]
    pub kind: Kind,
    #[serde(default)]
    pub compress: Compress,
    /// The kind's options; the kinds without any take none.
    #[serde(default)]
    pub options: serde_json::Map<String, serde_json::Value>,
}

impl AssetSpec {
    fn options_as<T: serde::de::DeserializeOwned>(&self) -> Result<T> {
        serde_json::from_value(serde_json::Value::Object(self.options.clone())).context("options")
    }

    /// The texture options, checked; an error for options on a kind without any.
    fn texture_options(&self) -> Result<TextureOptions> {
        self.options_as::<TextureSpec>()?
            .options()
            .context("options")
    }

    /// The files the asset is cooked from, under the manifest's root: its own path, or for a
    /// material or a displacement the maps its options name (its path is then only its name).
    fn source_paths(&self) -> Result<Vec<String>> {
        let paths = match self.kind {
            Kind::Json | Kind::Blob | Kind::Texture => vec![self.path.clone()],
            Kind::Material => {
                let spec: MaterialSpec = self.options_as()?;
                vec![spec.color, spec.normal]
            }
            Kind::Displacement => vec![self.options_as::<DisplacementSpec>()?.height],
        };
        for path in &paths {
            ember_formats::asset_id::check_asset_path(path)
                .with_context(|| format!("source `{path}`"))?;
        }
        Ok(paths)
    }

    fn check_options(&self) -> Result<()> {
        match self.kind {
            Kind::Texture => self.texture_options().map(|_| ()),
            Kind::Material | Kind::Displacement => self.source_paths().map(|_| ()),
            Kind::Json | Kind::Blob => {
                ensure!(
                    self.options.is_empty(),
                    "options: a {:?} asset takes none",
                    self.kind
                );
                Ok(())
            }
        }
    }
}

#[derive(Deserialize, Debug, Clone)]
#[serde(deny_unknown_fields)]
struct ManifestFile {
    root: Option<String>,
    assets: Vec<AssetSpec>,
}

/// A parsed manifest, with each asset's source file and ID.
#[derive(Debug, Clone)]
pub struct Manifest {
    pub path: PathBuf,
    pub root: PathBuf,
    pub assets: Vec<(AssetSpec, AssetId)>,
}

impl Manifest {
    pub fn load(path: &Path) -> Result<Self> {
        let text = fs::read_to_string(path)
            .with_context(|| format!("reading the manifest {}", path.display()))?;
        Self::parse(path, &text)
    }

    pub fn parse(path: &Path, text: &str) -> Result<Self> {
        let file: ManifestFile = serde_json::from_str(text)
            .with_context(|| format!("{}: not a package manifest", path.display()))?;
        let base = path.parent().unwrap_or_else(|| Path::new("."));
        let root = base.join(file.root.as_deref().unwrap_or("."));

        let mut assets = Vec::with_capacity(file.assets.len());
        for (i, spec) in file.assets.into_iter().enumerate() {
            let id = asset_id(&spec.path)
                .with_context(|| format!("{}: assets[{i}].path", path.display()))?;
            spec.check_options()
                .with_context(|| format!("{}: assets[{i}] (`{}`)", path.display(), spec.path))?;
            if let Some((other, _)) = assets.iter().find(|(_, other_id)| *other_id == id) {
                let other: &AssetSpec = other;
                bail!(
                    "{}: assets[{i}].path `{}` is the same asset as `{}`",
                    path.display(),
                    spec.path,
                    other.path
                );
            }
            assets.push((spec, id));
        }
        Ok(Self {
            path: path.to_path_buf(),
            root,
            assets,
        })
    }

    /// The asset's source files (checked when the manifest loaded).
    pub fn sources(&self, spec: &AssetSpec) -> Vec<PathBuf> {
        spec.source_paths()
            .unwrap_or_default()
            .iter()
            .map(|path| self.root.join(path))
            .collect()
    }
}

/// A cooked file: `T`'s header (a FileHeader over `payload`), then the payload.
fn with_header<T: CppLayout>(payload: &[u8]) -> Vec<u8> {
    let header = FileHeader::for_payload::<T>(0, payload);
    let mut out = Vec::with_capacity(std::mem::size_of::<FileHeader>() + payload.len());
    out.extend_from_slice(bytemuck::bytes_of(&header));
    out.extend_from_slice(payload);
    out
}

/// One package entry an asset cooked into.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CookedEntry {
    pub id: AssetId,
    pub asset_type: AssetType,
    pub file: Vec<u8>,
}

/// A source file as read.
pub struct Source {
    pub path: PathBuf,
    pub bytes: Vec<u8>,
}

fn image_of(source: &Source) -> Result<ember_tex::decode::Rgba> {
    ember_tex::decode::decode(&source.bytes)
        .with_context(|| format!("{}: not an image", source.path.display()))
}

/// One asset's entries (its own first) from its sources (Manifest::sources' order).
pub fn cook_asset(spec: &AssetSpec, id: AssetId, sources: &[Source]) -> Result<Vec<CookedEntry>> {
    let source = sources[0].path.as_path();
    let input = sources[0].bytes.as_slice();
    let one = |asset_type, file| {
        vec![CookedEntry {
            id,
            asset_type,
            file,
        }]
    };
    match spec.kind {
        Kind::Json => {
            serde_json::from_slice::<serde_json::Value>(input)
                .with_context(|| format!("{}: not valid JSON", source.display()))?;
            Ok(one(AssetType::Json, with_header::<JsonHeader>(input)))
        }
        Kind::Blob => Ok(one(AssetType::Blob, with_header::<BlobHeader>(input))),
        Kind::Material => {
            let spec: MaterialSpec = spec.options_as()?;
            let baked = ember_tex::material::bake(
                &image_of(&sources[0])?,
                &image_of(&sources[1])?,
                spec.size,
            )?;
            Ok(one(AssetType::Material, ember_tex::material::cook(&baked)?))
        }
        Kind::Displacement => {
            let spec: DisplacementSpec = spec.options_as()?;
            let baked = ember_tex::displacement::bake(
                &image_of(&sources[0])?,
                spec.size,
                spec.depth,
                spec.edge_fade,
            )?;
            Ok(one(
                AssetType::Displacement,
                ember_tex::displacement::cook(&baked)?,
            ))
        }
        Kind::Texture => {
            let image = image_of(&sources[0])?;
            let fallback_id = asset_id(&format!("{}#fallback", spec.path))?;
            let cooked = ember_tex::texture::cook(&image, &spec.texture_options()?, fallback_id)
                .with_context(|| format!("{}", source.display()))?;

            let mut entries = one(AssetType::Texture, cooked.texture);
            if let Some(file) = cooked.fallback {
                entries.push(CookedEntry {
                    id: fallback_id,
                    asset_type: AssetType::Texture,
                    file,
                });
            }
            Ok(entries)
        }
    }
}

/// Every cooked format's name, version and layout hash, in the generator's order.
fn format_identity() -> String {
    ember_formats::codegen::format_stamps(&ember_formats::codegen::modules())
        .iter()
        .map(|s| format!("{}:{}:{:08x}", s.name, s.version, s.layout_hash))
        .collect::<Vec<_>>()
        .join(",")
}

/// Each source's length (u64) and bytes, in order: two sources cannot run into one another.
fn cache_key(spec: &AssetSpec, sources: &[Source]) -> u64 {
    let identity = format!(
        "ember-cook {COOKER_VERSION} [{}] {:?} {:?} {} {}",
        format_identity(),
        spec.kind,
        spec.compress,
        serde_json::Value::Object(spec.options.clone()),
        spec.path
    );
    let mut hash = identity
        .bytes()
        .chain([0u8])
        .fold(FNV1A64_BASIS, fnv1a64_byte);
    for source in sources {
        hash = (source.bytes.len() as u64)
            .to_le_bytes()
            .into_iter()
            .chain(source.bytes.iter().copied())
            .fold(hash, fnv1a64_byte);
    }
    hash
}

/// A prepared entry of an asset: its id and type, and how it is stored.
#[derive(Debug, Clone, PartialEq, Eq)]
struct PreparedEntry {
    id: AssetId,
    asset_type: AssetType,
    prepared: Prepared,
}

/// A cache file: the entry count (u32), then per entry its id (u64), type and compression bytes,
/// inflated size and stored size (u32 each), then the stored bytes.
fn encode_prepared(entries: &[PreparedEntry]) -> Vec<u8> {
    let mut out = Vec::new();
    out.extend_from_slice(&(entries.len() as u32).to_le_bytes());
    for entry in entries {
        out.extend_from_slice(&entry.id.value.to_le_bytes());
        out.push(entry.asset_type as u8);
        out.push(entry.prepared.compression as u8);
        out.extend_from_slice(&(entry.prepared.bytes as u32).to_le_bytes());
        out.extend_from_slice(&(entry.prepared.stored.len() as u32).to_le_bytes());
        out.extend_from_slice(&entry.prepared.stored);
    }
    out
}

/// None for a cache file that does not decode (damaged or from elsewhere): cooked again.
fn decode_prepared(bytes: &[u8]) -> Option<Vec<PreparedEntry>> {
    fn take<'a>(bytes: &mut &'a [u8], n: usize) -> Option<&'a [u8]> {
        let (head, rest) = bytes.split_at_checked(n)?;
        *bytes = rest;
        Some(head)
    }
    fn u32_of(bytes: &mut &[u8]) -> Option<u32> {
        Some(u32::from_le_bytes(take(bytes, 4)?.try_into().ok()?))
    }

    let mut rest = bytes;
    let count = u32_of(&mut rest)?;
    if count == 0 {
        return None;
    }
    let mut entries = Vec::new();
    for _ in 0..count {
        let id = u64::from_le_bytes(take(&mut rest, 8)?.try_into().ok()?);
        let kind = take(&mut rest, 2)?;
        let asset_type = *bytemuck::checked::try_from_bytes::<AssetType>(&kind[..1]).ok()?;
        let compression = match kind[1] {
            0 => Compression::None,
            1 => Compression::Deflate,
            _ => return None,
        };
        let size = u32_of(&mut rest)? as usize;
        let stored_bytes = u32_of(&mut rest)? as usize;
        let stored = take(&mut rest, stored_bytes)?.to_vec();
        if stored.is_empty() {
            return None;
        }
        entries.push(PreparedEntry {
            id: AssetId { value: id },
            asset_type,
            prepared: Prepared {
                compression,
                stored,
                bytes: size,
            },
        });
    }
    rest.is_empty().then_some(entries)
}

/// What a cook made.
#[derive(Debug)]
pub struct CookOutput {
    pub package: Vec<u8>,
    /// Every file the package depends on: the manifest first, then each asset's source.
    pub inputs: Vec<PathBuf>,
    pub cache_hits: usize,
}

/// Cooks `manifest` into a package, through `cache` when given.
pub fn cook(manifest: &Manifest, cache: Option<&Path>) -> Result<CookOutput> {
    if let Some(dir) = cache {
        fs::create_dir_all(dir).with_context(|| format!("creating the cache {}", dir.display()))?;
    }

    let prepared: Vec<(Vec<PreparedEntry>, bool)> = manifest
        .assets
        .par_iter()
        .map(|(spec, id)| -> Result<(Vec<PreparedEntry>, bool)> {
            let sources = manifest
                .sources(spec)
                .into_iter()
                .map(|path| {
                    let bytes = fs::read(&path).with_context(|| {
                        format!(
                            "{}: asset `{}` ({})",
                            manifest.path.display(),
                            spec.path,
                            path.display()
                        )
                    })?;
                    Ok(Source { path, bytes })
                })
                .collect::<Result<Vec<_>>>()?;

            let cache_file =
                cache.map(|dir| dir.join(format!("{:016x}.cooked", cache_key(spec, &sources))));
            if let Some(hit) = cache_file
                .as_ref()
                .and_then(|file| fs::read(file).ok())
                .and_then(|bytes| decode_prepared(&bytes))
            {
                return Ok((hit, true));
            }

            let entries: Vec<PreparedEntry> = cook_asset(spec, *id, &sources)
                .with_context(|| format!("{}: asset `{}`", manifest.path.display(), spec.path))?
                .into_iter()
                .map(|entry| PreparedEntry {
                    id: entry.id,
                    asset_type: entry.asset_type,
                    prepared: prepare(entry.file, spec.compress.policy()),
                })
                .collect();
            if let Some(file) = cache_file {
                // A cache that cannot be written only makes the next cook slower.
                let _ = fs::write(file, encode_prepared(&entries));
            }
            Ok((entries, false))
        })
        .collect::<Result<_>>()?;

    let mut builder = PackageBuilder::new();
    let mut cache_hits = 0;
    for ((spec, _), (entries, hit)) in manifest.assets.iter().zip(prepared) {
        cache_hits += usize::from(hit);
        for entry in entries {
            builder
                .add_prepared(entry.id, entry.asset_type, entry.prepared)
                .with_context(|| format!("{}: asset `{}`", manifest.path.display(), spec.path))?;
        }
    }

    let mut inputs = vec![manifest.path.clone()];
    inputs.extend(
        manifest
            .assets
            .iter()
            .flat_map(|(spec, _)| manifest.sources(spec)),
    );
    Ok(CookOutput {
        package: builder.build()?,
        inputs,
        cache_hits,
    })
}

/// A Makefile-style depfile (what Ninja reads): `out: inputs...`, spaces escaped.
pub fn depfile(out: &Path, inputs: &[PathBuf]) -> String {
    let escape = |path: &Path| {
        path.to_string_lossy()
            .replace('\\', "/")
            .replace(' ', "\\ ")
    };
    let mut text = format!("{}:", escape(out));
    for input in inputs {
        text.push_str(" \\\n  ");
        text.push_str(&escape(input));
    }
    text.push('\n');
    text
}

#[cfg(test)]
mod tests {
    use super::*;
    use ember_pack::read_package;

    /// A scratch folder of this test process's own, emptied first.
    fn scratch(name: &str) -> PathBuf {
        let dir = std::env::temp_dir()
            .join(format!("ember-cook-tests-{}", std::process::id()))
            .join(name);
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn write_sources(dir: &Path) -> PathBuf {
        fs::create_dir_all(dir.join("assets/sub")).unwrap();
        fs::write(dir.join("assets/config.json"), br#"{ "name": "test" }"#).unwrap();
        fs::write(dir.join("assets/sub/Big.TXT"), "ember ".repeat(4000)).unwrap();
        let manifest = dir.join("pkg/test.json");
        fs::create_dir_all(manifest.parent().unwrap()).unwrap();
        fs::write(
            &manifest,
            r#"{ "root": "../assets", "assets": [
                { "path": "config.json", "type": "json" },
                { "path": "sub/Big.TXT", "type": "blob" } ] }"#,
        )
        .unwrap();
        manifest
    }

    #[test]
    fn cooks_a_manifest_in_its_order() {
        let dir = scratch("cook-order");
        let manifest = Manifest::load(&write_sources(&dir)).unwrap();
        let output = cook(&manifest, None).unwrap();
        let view = read_package(&output.package).unwrap();

        let config = view.find(asset_id("config.json").unwrap()).unwrap();
        let big = view.find(asset_id("sub/big.txt").unwrap()).unwrap();
        assert!(
            config.offset_sectors < big.offset_sectors,
            "laid out in the manifest's order"
        );
        assert_eq!(config.asset_type, AssetType::Json);
        assert_eq!(big.compression, Compression::Deflate);

        let contents = view.contents(config).unwrap();
        assert_eq!(&contents[..4], b"EJSN");
        assert_eq!(&contents[16..], br#"{ "name": "test" }"#);
        assert_eq!(output.inputs.len(), 3);
    }

    #[test]
    fn the_same_inputs_make_the_same_bytes_and_hit_the_cache() {
        let dir = scratch("cook-cache");
        let manifest = Manifest::load(&write_sources(&dir)).unwrap();
        let cache = dir.join("cache");

        let first = cook(&manifest, Some(&cache)).unwrap();
        let second = cook(&manifest, Some(&cache)).unwrap();
        assert_eq!(first.cache_hits, 0);
        assert_eq!(second.cache_hits, 2);
        assert_eq!(first.package, second.package);
        assert_eq!(first.package, cook(&manifest, None).unwrap().package);

        // A changed input misses; the other asset still hits.
        fs::write(dir.join("assets/config.json"), br#"{ "name": "other" }"#).unwrap();
        assert_eq!(cook(&manifest, Some(&cache)).unwrap().cache_hits, 1);
    }

    #[test]
    fn names_what_is_wrong_with_a_manifest() {
        let path = Path::new("pkg/m.json");
        let error = |text: &str| format!("{:#}", Manifest::parse(path, text).unwrap_err());

        assert!(
            error(r#"{ "assets": [ { "path": "a", "type": "image" } ] }"#)
                .contains("unknown variant")
        );
        assert!(error(r#"{ "assets": [], "extra": 1 }"#).contains("unknown field"));
        assert!(
            error(r#"{ "assets": [ { "path": "../a", "type": "blob" } ] }"#)
                .contains("assets[0].path")
        );
        assert!(
            error(r#"{ "assets": [ { "path": "a", "type": "blob" }, { "path": "A", "type": "json" } ] }"#)
                .contains("same asset")
        );
    }

    #[test]
    fn names_a_missing_source_and_bad_json() {
        let dir = scratch("cook-errors");
        let manifest = dir.join("m.json");
        fs::write(
            &manifest,
            r#"{ "assets": [ { "path": "missing.bin", "type": "blob" } ] }"#,
        )
        .unwrap();
        let error = format!(
            "{:#}",
            cook(&Manifest::load(&manifest).unwrap(), None).unwrap_err()
        );
        assert!(error.contains("missing.bin"), "{error}");

        fs::write(dir.join("bad.json"), b"{ nope").unwrap();
        fs::write(
            &manifest,
            r#"{ "assets": [ { "path": "bad.json", "type": "json" } ] }"#,
        )
        .unwrap();
        let error = format!(
            "{:#}",
            cook(&Manifest::load(&manifest).unwrap(), None).unwrap_err()
        );
        assert!(error.contains("not valid JSON"), "{error}");
    }

    #[test]
    fn a_damaged_cache_entry_is_cooked_again() {
        let entries = vec![
            PreparedEntry {
                id: AssetId { value: 5 },
                asset_type: AssetType::Texture,
                prepared: prepare(b"abc".to_vec(), CompressionPolicy::Never),
            },
            PreparedEntry {
                id: AssetId { value: 6 },
                asset_type: AssetType::Blob,
                prepared: prepare(vec![1; 300], CompressionPolicy::Always),
            },
        ];
        let bytes = encode_prepared(&entries);
        assert_eq!(decode_prepared(&bytes), Some(entries));

        assert!(decode_prepared(&[]).is_none());
        assert!(decode_prepared(&[0, 0, 0, 0]).is_none(), "no entries");
        assert!(
            decode_prepared(&bytes[..bytes.len() - 1]).is_none(),
            "cut short"
        );
        let mut longer = bytes.clone();
        longer.push(0);
        assert!(decode_prepared(&longer).is_none(), "trailing bytes");
        let mut bad_type = bytes.clone();
        bad_type[12] = 200;
        assert!(decode_prepared(&bad_type).is_none(), "no such type");
        let mut bad_compression = bytes;
        bad_compression[13] = 9;
        assert!(
            decode_prepared(&bad_compression).is_none(),
            "no such compression"
        );
    }

    /// A PNG of `width` x `height` opaque pixels from `pixel`.
    fn png(path: &Path, width: u32, height: u32, pixel: impl Fn(u32, u32) -> [u8; 4]) {
        let mut image = image::RgbaImage::new(width, height);
        for (x, y, p) in image.enumerate_pixels_mut() {
            *p = image::Rgba(pixel(x, y));
        }
        image.save(path).unwrap();
    }

    #[test]
    fn cooks_a_texture_and_its_fallback() {
        let dir = scratch("cook-texture");
        png(&dir.join("big.png"), 64, 64, |x, y| {
            [(x * 4) as u8, (y * 4) as u8, 90, 255]
        });
        png(&dir.join("small.png"), 16, 16, |x, _| {
            [(x * 16) as u8, 0, 0, 255]
        });
        let manifest = dir.join("m.json");
        fs::write(
            &manifest,
            r#"{ "assets": [
                { "path": "big.png", "type": "texture", "options": { "format": "indexed8" } },
                { "path": "small.png", "type": "texture", "options": { "mips": false } } ] }"#,
        )
        .unwrap();

        let cache = dir.join("cache");
        let output = cook(&Manifest::load(&manifest).unwrap(), Some(&cache)).unwrap();
        let view = read_package(&output.package).unwrap();
        assert_eq!(view.entries.len(), 3, "big, its fallback, small");

        let big = view.find(asset_id("big.png").unwrap()).unwrap();
        let fallback = view.find(asset_id("big.png#fallback").unwrap()).unwrap();
        let small = view.find(asset_id("small.png").unwrap()).unwrap();
        assert_eq!(big.asset_type, AssetType::Texture);
        assert!(
            big.offset_sectors < fallback.offset_sectors
                && fallback.offset_sectors < small.offset_sectors
        );

        let texture = ember_tex::texture::read(&view.contents(big).unwrap()).unwrap();
        assert_eq!(
            texture.header.fallback,
            asset_id("big.png#fallback").unwrap()
        );
        assert_eq!(texture.header.levels, 4);
        let small_texture = ember_tex::texture::read(&view.contents(small).unwrap()).unwrap();
        assert_eq!(small_texture.header.levels, 1);

        let again = cook(&Manifest::load(&manifest).unwrap(), Some(&cache)).unwrap();
        assert_eq!(again.cache_hits, 2);
        assert_eq!(again.package, output.package);
    }

    #[test]
    fn options_belong_to_their_kind() {
        let path = Path::new("m.json");
        let error = |text: &str| format!("{:#}", Manifest::parse(path, text).unwrap_err());
        assert!(
            error(r#"{ "assets": [ { "path": "a", "type": "blob", "options": { "size": 4 } } ] }"#)
                .contains("takes none")
        );
        assert!(
            error(r#"{ "assets": [ { "path": "a", "type": "texture", "options": { "colour": 1 } } ] }"#)
                .contains("unknown field")
        );
        assert!(
            error(r#"{ "assets": [ { "path": "a", "type": "texture", "options": { "format": "dxt1" } } ] }"#)
                .contains("unknown texture format")
        );
        assert!(Manifest::parse(
            path,
            r#"{ "assets": [ { "path": "a", "type": "texture", "options": { "format": "rgba5551", "size": 64 } } ] }"#
        )
        .is_ok());
    }

    #[test]
    fn the_cache_key_names_the_formats() {
        let identity = format_identity();
        assert!(identity.contains("Texture:"), "{identity}");
        assert!(identity.contains("Package:"), "{identity}");

        let spec = AssetSpec {
            path: "a.png".into(),
            kind: Kind::Texture,
            compress: Compress::Auto,
            options: serde_json::Map::new(),
        };
        let source = |bytes: &[u8]| Source {
            path: PathBuf::from("a.png"),
            bytes: bytes.to_vec(),
        };
        let key = |sources: &[&[u8]]| {
            let sources: Vec<Source> = sources.iter().map(|b| source(b)).collect();
            cache_key(&spec, &sources)
        };
        assert_eq!(key(&[b"x"]), key(&[b"x"]));
        assert_ne!(key(&[b"x"]), key(&[b"y"]));
        assert_ne!(
            key(&[b"ab", b"c"]),
            key(&[b"a", b"bc"]),
            "sources do not run together"
        );
    }

    #[test]
    fn cooks_materials_and_displacements_from_their_maps() {
        let dir = scratch("cook-surfaces");
        fs::create_dir_all(dir.join("maps")).unwrap();
        png(&dir.join("maps/color.png"), 16, 16, |x, y| {
            [(x * 16) as u8, (y * 16) as u8, 60, 255]
        });
        png(&dir.join("maps/normal.png"), 16, 16, |x, _| {
            [128 + (x as u8) * 4, 128, 255, 255]
        });
        png(&dir.join("maps/height.png"), 32, 32, |x, y| {
            [((x + y) * 4) as u8, 0, 0, 255]
        });
        let manifest = dir.join("m.json");
        fs::write(
            &manifest,
            r#"{ "assets": [
                { "path": "walls.emat", "type": "material",
                  "options": { "color": "maps/color.png", "normal": "maps/normal.png", "size": 8 } },
                { "path": "walls.edis", "type": "displacement",
                  "options": { "height": "maps/height.png", "size": 128 } } ] }"#,
        )
        .unwrap();

        let loaded = Manifest::load(&manifest).unwrap();
        let output = cook(&loaded, None).unwrap();
        assert_eq!(output.inputs.len(), 4, "the manifest and the three maps");
        assert!(
            output.inputs[1].ends_with("maps/color.png")
                && output.inputs[2].ends_with("maps/normal.png")
        );

        let view = read_package(&output.package).unwrap();
        let material = view.find(asset_id("walls.emat").unwrap()).unwrap();
        let displacement = view.find(asset_id("walls.edis").unwrap()).unwrap();
        assert_eq!(material.asset_type, AssetType::Material);
        assert_eq!(displacement.asset_type, AssetType::Displacement);

        let read = ember_tex::material::read(&view.contents(material).unwrap()).unwrap();
        assert_eq!((read.header.width, read.header.height), (8, 8));
        let read = ember_tex::displacement::read(&view.contents(displacement).unwrap()).unwrap();
        assert_eq!(read.header.size, 128);
        assert_eq!(
            read.header.depth, 0.06f32,
            "ember-tex displacement's default"
        );

        // A changed map misses the cache; the other asset still hits.
        let cache = dir.join("cache");
        assert_eq!(cook(&loaded, Some(&cache)).unwrap().cache_hits, 0);
        png(&dir.join("maps/normal.png"), 16, 16, |_, y| {
            [128, 128 + (y as u8) * 4, 255, 255]
        });
        assert_eq!(cook(&loaded, Some(&cache)).unwrap().cache_hits, 1);
    }

    #[test]
    fn a_surface_names_its_maps() {
        let path = Path::new("m.json");
        let error = |text: &str| format!("{:#}", Manifest::parse(path, text).unwrap_err());
        assert!(error(r#"{ "assets": [ { "path": "a", "type": "material", "options": { "color": "c.png" } } ] }"#)
            .contains("missing field `normal`"));
        assert!(error(r#"{ "assets": [ { "path": "a", "type": "displacement", "options": { "height": "../h.png" } } ] }"#)
            .contains("source `../h.png`"));
        assert!(error(r#"{ "assets": [ { "path": "a", "type": "displacement", "options": { "height": "h.png", "fade": 1 } } ] }"#)
            .contains("unknown field"));
    }

    #[test]
    fn writes_a_depfile() {
        let text = depfile(
            Path::new("out dir/x.epk"),
            &[PathBuf::from("m.json"), PathBuf::from("a b.png")],
        );
        assert_eq!(text, "out\\ dir/x.epk: \\\n  m.json \\\n  a\\ b.png\n");
    }
}
