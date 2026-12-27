// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lib.rs
// Brief: ember-cook's library (D-68): a package manifest cooked into an `.epk`. Each asset is
//        cooked (json, blob), its storage decided (ember-pack), cached by content, and packed in
//        the manifest's order, which is the order the game reads them.
//
//   {
//     "root": "../assets",                    // optional: asset paths are relative to it
//     "assets": [                             // the manifest's order is the package's
//       { "path": "config.json", "type": "json" },
//       { "path": "fonts/ter-u16b.bdf", "type": "blob", "compress": "auto" }
//     ]
//   }
//
// The cache (`--cache`) holds each asset as stored, keyed by FNV-1a 64 of the cooker's version,
// the asset's type and options, and its input's bytes: a hit skips cooking and deflating. A key
// collision would reuse the wrong bytes; at 64 bits that needs billions of distinct inputs.
// ================================================================================================

use anyhow::{Context, Result, bail};
use ember_formats::asset_id::asset_id;
use ember_formats::common::{AssetId, AssetType, FileHeader};
use ember_formats::hash::{FNV1A64_BASIS, fnv1a64_byte};
use ember_formats::layout::CppLayout;
use ember_formats::package::Compression;
use ember_formats::raw::{BlobHeader, JsonHeader};
use ember_pack::{CompressionPolicy, PackageBuilder, Prepared, prepare};
use rayon::prelude::*;
use serde::Deserialize;
use std::fs;
use std::path::{Path, PathBuf};

/// Part of every cache key: a cooker change that alters output bumps it, so old entries miss.
const COOKER_VERSION: u32 = 1;

#[derive(Deserialize, Debug, Clone, Copy, PartialEq, Eq)]
#[serde(rename_all = "lowercase")]
pub enum Kind {
    Json,
    Blob,
}

impl Kind {
    fn asset_type(self) -> AssetType {
        match self {
            Kind::Json => AssetType::Json,
            Kind::Blob => AssetType::Blob,
        }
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

    pub fn source(&self, spec: &AssetSpec) -> PathBuf {
        self.root.join(&spec.path)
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

/// One asset's cooked file from its source bytes.
pub fn cook_asset(kind: Kind, source: &Path, input: &[u8]) -> Result<Vec<u8>> {
    match kind {
        Kind::Json => {
            serde_json::from_slice::<serde_json::Value>(input)
                .with_context(|| format!("{}: not valid JSON", source.display()))?;
            Ok(with_header::<JsonHeader>(input))
        }
        Kind::Blob => Ok(with_header::<BlobHeader>(input)),
    }
}

fn cache_key(spec: &AssetSpec, input: &[u8]) -> u64 {
    let identity = format!(
        "ember-cook {COOKER_VERSION} {:?} {:?}",
        spec.kind, spec.compress
    );
    identity
        .bytes()
        .chain([0u8])
        .chain(input.iter().copied())
        .fold(FNV1A64_BASIS, fnv1a64_byte)
}

/// A cache entry: the compression byte, the inflated size (u32), then the stored bytes.
fn encode_prepared(prepared: &Prepared) -> Vec<u8> {
    let mut out = Vec::with_capacity(5 + prepared.stored.len());
    out.push(prepared.compression as u8);
    out.extend_from_slice(&(prepared.bytes as u32).to_le_bytes());
    out.extend_from_slice(&prepared.stored);
    out
}

/// None for a cache file that does not decode (damaged or from elsewhere): cooked again.
fn decode_prepared(bytes: &[u8]) -> Option<Prepared> {
    let (&compression, rest) = bytes.split_first()?;
    let compression = match compression {
        0 => Compression::None,
        1 => Compression::Deflate,
        _ => return None,
    };
    let size: [u8; 4] = rest.get(..4)?.try_into().ok()?;
    let stored = rest[4..].to_vec();
    if stored.is_empty() {
        return None;
    }
    Some(Prepared {
        compression,
        stored,
        bytes: u32::from_le_bytes(size) as usize,
    })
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

    let prepared: Vec<(Prepared, bool)> = manifest
        .assets
        .par_iter()
        .map(|(spec, _)| -> Result<(Prepared, bool)> {
            let source = manifest.source(spec);
            let input = fs::read(&source).with_context(|| {
                format!(
                    "{}: asset `{}` ({})",
                    manifest.path.display(),
                    spec.path,
                    source.display()
                )
            })?;

            let cache_file =
                cache.map(|dir| dir.join(format!("{:016x}.cooked", cache_key(spec, &input))));
            if let Some(hit) = cache_file
                .as_ref()
                .and_then(|file| fs::read(file).ok())
                .and_then(|bytes| decode_prepared(&bytes))
            {
                return Ok((hit, true));
            }

            let ready = prepare(
                cook_asset(spec.kind, &source, &input)?,
                spec.compress.policy(),
            );
            if let Some(file) = cache_file {
                // A cache that cannot be written only makes the next cook slower.
                let _ = fs::write(file, encode_prepared(&ready));
            }
            Ok((ready, false))
        })
        .collect::<Result<_>>()?;

    let mut builder = PackageBuilder::new();
    let mut cache_hits = 0;
    for ((spec, id), (ready, hit)) in manifest.assets.iter().zip(prepared) {
        cache_hits += usize::from(hit);
        builder
            .add_prepared(*id, spec.kind.asset_type(), ready)
            .with_context(|| format!("{}: asset `{}`", manifest.path.display(), spec.path))?;
    }

    let mut inputs = vec![manifest.path.clone()];
    inputs.extend(
        manifest
            .assets
            .iter()
            .map(|(spec, _)| manifest.source(spec)),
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
        assert!(decode_prepared(&[]).is_none());
        assert!(decode_prepared(&[7, 1, 0, 0, 0, 9]).is_none());
        assert!(decode_prepared(&[0, 1, 0, 0, 0]).is_none());
        let prepared = prepare(b"abc".to_vec(), CompressionPolicy::Never);
        assert_eq!(decode_prepared(&encode_prepared(&prepared)), Some(prepared));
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
