// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.rs
// Brief: ember-tex's command line: `splash` (cmake/EmberSplash.cmake), `material` and
//        `displacement` (cmake/EmberTex.cmake), each baking C++ sources the build compiles in, and
//        `texture`, an image cooked to an .etex (ember-cook's `texture` kind does the same).
// ================================================================================================

use anyhow::{Context, Result, bail, ensure};
use clap::{Args, Parser, Subcommand};
use ember_formats::asset_id::asset_id;
use ember_tex::{decode, displacement, material, splash, texture};
use std::path::{Path, PathBuf};

#[derive(Parser)]
#[command(
    name = "ember-tex",
    about = "Ember's image baker: the boot splash, materials, displacement maps and textures"
)]
struct Cli {
    #[command(subcommand)]
    command: Command,
}

#[derive(Subcommand)]
enum Command {
    /// An image into a boot splash source file (a 512x192 8-bit palette image).
    Splash(SplashArgs),
    /// A colour map and a NormalGL map into a material source file.
    Material(MaterialArgs),
    /// A height map into a displacement source file (points at four levels, and the relief).
    Displacement(DisplacementArgs),
    /// An image into an .etex texture (mips, GS memory image), and its fallback.
    Texture(TextureArgs),
}

#[derive(Args)]
struct SplashArgs {
    /// The image (PNG, JPEG or TGA).
    #[arg(long)]
    input: PathBuf,
    /// The image's name, PascalCase: the symbol is ember::splash::k<Name>.
    #[arg(long)]
    name: String,
    /// Where <stem>.splash.cpp and .hpp go.
    #[arg(long)]
    output_dir: PathBuf,
    /// The generated files' name, snake_case.
    #[arg(long)]
    stem: String,
    /// r,g,b behind the image and around it.
    #[arg(long, default_value = "0,0,0")]
    background: String,
    /// Also write the quantised picture as this PNG.
    #[arg(long)]
    preview: Option<PathBuf>,
}

#[derive(Args)]
struct MaterialArgs {
    /// The colour map (PNG, JPEG or TGA).
    #[arg(long)]
    color: PathBuf,
    /// The normal map, NormalGL (+y up the image).
    #[arg(long)]
    normal: PathBuf,
    /// The material's name, PascalCase: the symbol is ember::material::k<Name>.
    #[arg(long)]
    name: String,
    /// Where <stem>.material.cpp and .hpp go.
    #[arg(long)]
    output_dir: PathBuf,
    /// The generated files' name, snake_case.
    #[arg(long)]
    stem: String,
    /// The baked maps' width and height: a power of two from 128 (an Indexed8 texture) to 1024.
    #[arg(long, default_value_t = 512)]
    size: usize,
    /// Also write <stem>.color.png and <stem>.normals.png here.
    #[arg(long)]
    preview_dir: Option<PathBuf>,
}

#[derive(Args)]
struct DisplacementArgs {
    /// The height map (PNG, JPEG or TGA; its first channel, black low).
    #[arg(long)]
    height: PathBuf,
    /// The map's name, PascalCase: the symbol is ember::displacement::k<Name>.
    #[arg(long)]
    name: String,
    /// Where <stem>.displacement.cpp and .hpp go.
    #[arg(long)]
    output_dir: PathBuf,
    /// The generated files' name, snake_case.
    #[arg(long)]
    stem: String,
    /// The relief map's width and height: a power of two from 128 to 1024.
    #[arg(long, default_value_t = 512)]
    size: usize,
    /// The displacement at height 1 over the surface's side, for the relief's normals.
    #[arg(long, default_value_t = 0.06)]
    depth: f64,
    /// The share of the side over which heights fade to 0 at the borders (0 to 0.5).
    #[arg(long, default_value_t = 0.0625)]
    edge_fade: f64,
    /// Also write <stem>.relief.png and <stem>.heights.png here.
    #[arg(long)]
    preview_dir: Option<PathBuf>,
}

#[derive(Args)]
struct TextureArgs {
    /// The image (PNG, JPEG or TGA).
    #[arg(long)]
    input: PathBuf,
    /// The .etex to write.
    #[arg(long)]
    output: PathBuf,
    /// The texture's asset path, which names its fallback (`<path>#fallback`); the input's file
    /// name when not given.
    #[arg(long)]
    asset_path: Option<String>,
    /// Where the fallback goes, for a texture larger than 32 x 32 (not written when not given).
    #[arg(long)]
    fallback_output: Option<PathBuf>,
    /// auto, indexed8, indexed4, rgba32 or rgba5551.
    #[arg(long, default_value = "auto")]
    format: String,
    /// Level 0 only.
    #[arg(long)]
    no_mips: bool,
    /// The base level's width, a power of two (the height keeps the aspect).
    #[arg(long)]
    size: Option<usize>,
}

fn parse_colour(text: &str) -> Result<[u8; 3]> {
    let parts: Vec<&str> = text.split(',').map(str::trim).collect();
    let values: Option<Vec<u8>> = parts.iter().map(|p| p.parse::<u8>().ok()).collect();
    match values.as_deref() {
        Some(&[r, g, b]) => Ok([r, g, b]),
        _ => bail!("--background takes r,g,b from 0 to 255, not {text:?}"),
    }
}

fn is_pascal_case(name: &str) -> bool {
    name.starts_with(|c: char| c.is_ascii_uppercase())
        && name.chars().all(|c| c.is_ascii_alphanumeric())
}

fn is_snake_case(stem: &str) -> bool {
    !stem.is_empty()
        && stem
            .chars()
            .all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '_')
}

fn check_names(name: &str, stem: &str) -> Result<()> {
    ensure!(
        is_pascal_case(name),
        "--name must be PascalCase letters and digits, not {name:?}"
    );
    ensure!(
        is_snake_case(stem),
        "--stem must be snake_case, not {stem:?}"
    );
    Ok(())
}

fn file_name(path: &Path) -> String {
    path.file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_default()
}

fn run_splash(args: &SplashArgs) -> Result<()> {
    check_names(&args.name, &args.stem)?;
    let background = parse_colour(&args.background)?;
    let image = decode::read(&args.input)?;

    let baked = splash::bake(&image, background);
    splash::write_sources(
        &args.output_dir,
        &splash::Splash {
            name: &args.name,
            stem: &args.stem,
            image: &file_name(&args.input),
            width: splash::WIDTH,
            height: splash::HEIGHT,
            indices: &baked.indices,
            clut: &baked.clut,
            background,
        },
    )?;
    if let Some(preview) = &args.preview {
        splash::write_preview(preview, &baked)?;
    }
    Ok(())
}

fn run_material(args: &MaterialArgs) -> Result<()> {
    check_names(&args.name, &args.stem)?;
    ensure!(
        args.size.is_power_of_two() && (128..=1024).contains(&args.size),
        "--size is a power of two from 128 to 1024, not {}",
        args.size
    );
    let color = decode::read(&args.color)?;
    let normal = decode::read(&args.normal)?;

    let baked = material::bake(&color, &normal, args.size)?;
    material::write_sources(
        &args.output_dir,
        &material::MaterialOut {
            name: &args.name,
            stem: &args.stem,
            color_file: &file_name(&args.color),
            normal_file: &file_name(&args.normal),
            material: &baked,
        },
    )?;
    if let Some(dir) = &args.preview_dir {
        material::write_previews(dir, &args.stem, &baked)?;
    }
    Ok(())
}

fn run_displacement(args: &DisplacementArgs) -> Result<()> {
    check_names(&args.name, &args.stem)?;
    let height = decode::read(&args.height)?;

    let baked = displacement::bake(&height, args.size, args.depth, args.edge_fade)?;
    displacement::write_sources(
        &args.output_dir,
        &displacement::DisplacementOut {
            name: &args.name,
            stem: &args.stem,
            height_file: &file_name(&args.height),
            displacement: &baked,
        },
    )?;
    if let Some(dir) = &args.preview_dir {
        displacement::write_previews(dir, &args.stem, &baked)?;
    }
    Ok(())
}

fn run_texture(args: &TextureArgs) -> Result<()> {
    let image = decode::read(&args.input)?;
    let path = args
        .asset_path
        .clone()
        .unwrap_or_else(|| file_name(&args.input));
    let options = texture::TextureOptions {
        format: texture::FormatChoice::parse(&args.format)?,
        mips: !args.no_mips,
        size: args.size,
    };

    let cooked = texture::cook(&image, &options, asset_id(&format!("{path}#fallback"))?)?;
    std::fs::write(&args.output, &cooked.texture)
        .with_context(|| format!("writing {}", args.output.display()))?;
    if let (Some(out), Some(bytes)) = (&args.fallback_output, &cooked.fallback) {
        std::fs::write(out, bytes).with_context(|| format!("writing {}", out.display()))?;
    }
    Ok(())
}

fn main() -> std::process::ExitCode {
    let cli = Cli::parse();
    let result = match &cli.command {
        Command::Splash(args) => run_splash(args),
        Command::Material(args) => run_material(args),
        Command::Displacement(args) => run_displacement(args),
        Command::Texture(args) => run_texture(args),
    };
    match result {
        Ok(()) => std::process::ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("ember-tex: {error:#}");
            std::process::ExitCode::FAILURE
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn arguments_are_checked() {
        assert_eq!(parse_colour("16, 0,32").unwrap(), [16, 0, 32]);
        assert!(parse_colour("0,0").is_err());
        assert!(parse_colour("0,0,256").is_err());
        assert!(parse_colour("a,b,c").is_err());

        assert!(is_pascal_case("MyGame2"));
        assert!(!is_pascal_case("myGame"));
        assert!(!is_pascal_case("My_Game"));
        assert!(is_snake_case("my_game2"));
        assert!(!is_snake_case("MyGame"));
        assert!(!is_snake_case(""));
    }
}
