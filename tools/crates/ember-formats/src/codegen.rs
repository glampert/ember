// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: codegen.rs
// Brief: The C++ headers in engine/assets/formats/generated/, one a module (D-67): the structs and
//        enums, static_asserts on every size, alignment and field offset, each module's constants,
//        and each format's magic, version and layout hash. `ember-cook codegen` writes them.
//
// The output is what clang-format makes of it (one declaration a line, comments on lines of their
// own, includes sorted), so formatting the generated files changes nothing. The layout hash is FNV-1a
// 32 of a description of the module's types and of every module it uses, without the comments:
// any change a reader of the file would see changes it, and the version guard test then asks for
// the format's version to be bumped.
// ================================================================================================

use crate::hash::fnv1a32;
use crate::layout::{EnumLayout, Item, Module, StructLayout};
use std::collections::BTreeSet;
use std::fmt::Write;

/// Where the headers go, from the repository root.
pub const OUTPUT_DIR: &str = "engine/assets/formats/generated";

/// Every module, in an order where a module comes after those it uses.
pub fn modules() -> Vec<Module> {
    vec![
        crate::common::module(),
        crate::package::module(),
        crate::raw::module(),
        crate::texture::module(),
        crate::material::module(),
        crate::displacement::module(),
    ]
}

/// One generated file: its name in OUTPUT_DIR and its text.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct GeneratedFile {
    pub name: String,
    pub contents: String,
}

/// Every header, from `modules`.
pub fn generate(modules: &[Module]) -> Vec<GeneratedFile> {
    modules
        .iter()
        .map(|module| GeneratedFile {
            name: format!("{}.hpp", module.name),
            contents: emit_module(modules, module),
        })
        .collect()
}

/// A format's name, version and layout hash: what the version guard test pins.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FormatStamp {
    pub name: &'static str,
    pub version: u16,
    pub layout_hash: u32,
}

pub fn format_stamps(modules: &[Module]) -> Vec<FormatStamp> {
    let mut stamps = Vec::new();
    for module in modules {
        for item in &module.items {
            if let Item::Struct(StructLayout {
                format: Some(format),
                ..
            }) = item
            {
                stamps.push(FormatStamp {
                    name: format.name,
                    version: format.version,
                    layout_hash: layout_hash(modules, module),
                });
            }
        }
    }
    stamps
}

/// FNV-1a 32 of the descriptions of `module`'s items and of those of every module it uses.
pub fn layout_hash(modules: &[Module], module: &Module) -> u32 {
    let mut names = BTreeSet::new();
    collect_uses(modules, module, &mut names);

    let mut text = String::new();
    for used in modules.iter().filter(|m| names.contains(m.name)) {
        describe_module(used, &mut text);
    }
    fnv1a32(text.as_bytes())
}

fn collect_uses(modules: &[Module], module: &Module, names: &mut BTreeSet<&'static str>) {
    if !names.insert(module.name) {
        return;
    }
    for used in module.uses {
        let found = modules.iter().find(|m| m.name == *used).unwrap_or_else(|| {
            panic!(
                "module `{}` uses `{used}`, which is not in modules()",
                module.name
            )
        });
        collect_uses(modules, found, names);
    }
}

fn describe_module(module: &Module, out: &mut String) {
    writeln!(out, "module {}", module.name).unwrap();
    for constant in &module.constants {
        writeln!(
            out,
            "const {} {} = {}",
            constant.ty, constant.name, constant.value
        )
        .unwrap();
    }
    for item in &module.items {
        match item {
            Item::Enum(layout) => {
                write!(out, "enum {} : {} {{", layout.name, layout.underlying).unwrap();
                for variant in &layout.variants {
                    write!(out, " {} = {};", variant.name, variant.value).unwrap();
                }
                writeln!(out, " }}").unwrap();
            }
            Item::Struct(layout) => {
                write!(
                    out,
                    "struct {} size {} align {} {{",
                    layout.name, layout.size, layout.align
                )
                .unwrap();
                for field in &layout.fields {
                    write!(
                        out,
                        " {} {}{} @{};",
                        field.ty.base(),
                        field.name,
                        field.ty.extents(),
                        field.offset
                    )
                    .unwrap();
                }
                write!(out, " }}").unwrap();
                if let Some(format) = &layout.format {
                    write!(
                        out,
                        " format {} {:?} v{}",
                        format.name, format.magic, format.version
                    )
                    .unwrap();
                }
                writeln!(out).unwrap();
            }
        }
    }
}

fn emit_comment(out: &mut String, indent: &str, lines: &[&str]) {
    for line in lines {
        if line.is_empty() {
            writeln!(out, "{indent}//").unwrap();
        } else {
            writeln!(out, "{indent}// {line}").unwrap();
        }
    }
}

fn emit_module(modules: &[Module], module: &Module) -> String {
    let mut out = String::new();
    let rule = format!("// {}", "=".repeat(96));

    writeln!(out, "{rule}").unwrap();
    writeln!(out, "// Ember Engine: A PlayStation 2 Game Engine").unwrap();
    writeln!(out, "// License: MIT OR Apache-2.0").unwrap();
    writeln!(out, "// File: {}.hpp", module.name).unwrap();
    for (i, line) in module.brief.iter().enumerate() {
        let lead = if i == 0 { "Brief: " } else { "       " };
        writeln!(out, "// {lead}{line}").unwrap();
    }
    writeln!(out, "//").unwrap();
    writeln!(
        out,
        "// Generated by `ember-cook codegen` from tools/crates/ember-formats/src/{}.rs: do not edit.",
        module.name
    )
    .unwrap();
    writeln!(
        out,
        "// Change the Rust layout, bump its format's version and run `ember-cook codegen` (D-67)."
    )
    .unwrap();
    writeln!(out, "{rule}").unwrap();
    writeln!(out, "#pragma once").unwrap();
    writeln!(out).unwrap();

    let has_format = module.items.iter().any(|item| {
        matches!(
            item,
            Item::Struct(StructLayout {
                format: Some(_),
                ..
            })
        )
    });
    let has_struct = module
        .items
        .iter()
        .any(|item| matches!(item, Item::Struct(_)));

    let mut includes: BTreeSet<String> = module
        .uses
        .iter()
        .map(|used| format!("ember/{OUTPUT_DIR}/{used}.hpp"))
        .collect();
    includes.insert("ember/engine/types.hpp".to_string());
    if has_format {
        includes.insert("ember/engine/bits.hpp".to_string());
    }
    for include in &includes {
        writeln!(out, "#include \"{include}\"").unwrap();
    }
    if has_struct {
        writeln!(out).unwrap();
        writeln!(out, "#include <cstddef>").unwrap();
    }

    writeln!(out).unwrap();
    writeln!(out, "namespace ember::assets").unwrap();
    writeln!(out, "{{").unwrap();

    for constant in &module.constants {
        writeln!(out).unwrap();
        emit_comment(&mut out, "", constant.doc);
        writeln!(
            out,
            "constexpr {} {} = {};",
            constant.ty, constant.name, constant.value
        )
        .unwrap();
    }

    for item in &module.items {
        writeln!(out).unwrap();
        match item {
            Item::Enum(layout) => emit_enum(&mut out, layout),
            Item::Struct(layout) => emit_struct(&mut out, modules, module, layout),
        }
    }

    writeln!(out).unwrap();
    writeln!(out, "}} // namespace ember::assets").unwrap();
    out
}

fn emit_enum(out: &mut String, layout: &EnumLayout) {
    emit_comment(out, "", &layout.doc);
    writeln!(out, "enum class {} : {}", layout.name, layout.underlying).unwrap();
    writeln!(out, "{{").unwrap();
    for variant in &layout.variants {
        emit_comment(out, "    ", &variant.doc);
        writeln!(out, "    {} = {},", variant.name, variant.value).unwrap();
    }
    writeln!(out, "}};").unwrap();
    writeln!(out).unwrap();
    writeln!(
        out,
        "static_assert(sizeof({}) == {});",
        layout.name, layout.size
    )
    .unwrap();
}

fn emit_struct(out: &mut String, modules: &[Module], module: &Module, layout: &StructLayout) {
    emit_comment(out, "", &layout.doc);
    writeln!(out, "struct {}", layout.name).unwrap();
    writeln!(out, "{{").unwrap();
    for field in &layout.fields {
        emit_comment(out, "    ", &field.doc);
        writeln!(
            out,
            "    {} {}{};",
            field.ty.base(),
            field.name,
            field.ty.extents()
        )
        .unwrap();
    }
    writeln!(out).unwrap();
    writeln!(
        out,
        "    friend constexpr bool operator==(const {0}&, const {0}&) = default;",
        layout.name
    )
    .unwrap();
    writeln!(out, "}};").unwrap();
    writeln!(out).unwrap();

    writeln!(
        out,
        "static_assert(sizeof({}) == {});",
        layout.name, layout.size
    )
    .unwrap();
    writeln!(
        out,
        "static_assert(alignof({}) == {});",
        layout.name, layout.align
    )
    .unwrap();
    for field in &layout.fields {
        writeln!(
            out,
            "static_assert(offsetof({}, {}) == {});",
            layout.name, field.name, field.offset
        )
        .unwrap();
    }

    if let Some(format) = &layout.format {
        let magic: Vec<String> = format
            .magic
            .iter()
            .map(|&b| format!("'{}'", b as char))
            .collect();
        writeln!(out).unwrap();
        writeln!(
            out,
            "// {}: the file's first four bytes, the version this engine loads, the layout's hash.",
            format.name
        )
        .unwrap();
        writeln!(
            out,
            "constexpr u32 k{}Magic = make_4cc({});",
            format.name,
            magic.join(", ")
        )
        .unwrap();
        writeln!(
            out,
            "constexpr u16 k{}Version = {};",
            format.name, format.version
        )
        .unwrap();
        writeln!(
            out,
            "constexpr u32 k{}LayoutHash = 0x{:08x}u;",
            format.name,
            layout_hash(modules, module)
        )
        .unwrap();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A format's version and layout hash together. When a layout changes, this test fails: bump
    /// the format's version in its `#[cpp(...)]`, then put the new version and hash here.
    const STAMPS: &[(&str, u16, u32)] = &[
        ("Package", 2, 0x75c2_8c7a),
        ("Blob", 2, 0xc12a_519e),
        ("Json", 2, 0xc12a_519e),
        ("Texture", 3, 0x5074_0614),
        ("Material", 1, 0x16d6_fd0b),
        ("Displacement", 1, 0xecfa_1a94),
    ];

    #[test]
    fn a_changed_layout_bumps_its_version() {
        let stamps = format_stamps(&modules());
        assert_eq!(
            stamps.len(),
            STAMPS.len(),
            "a format was added or removed: update STAMPS"
        );

        for (stamp, &(name, version, hash)) in stamps.iter().zip(STAMPS) {
            assert_eq!(stamp.name, name);
            assert!(
                stamp.version != version || stamp.layout_hash == hash,
                "{name}'s layout changed (hash 0x{:08x}, was 0x{hash:08x}) but its version is still \
                 {version}: bump {name}'s version, then update STAMPS",
                stamp.layout_hash
            );
            assert!(
                stamp.version == version,
                "{name} is at version {} (hash 0x{:08x}): update STAMPS to match",
                stamp.version,
                stamp.layout_hash
            );
        }
    }

    #[test]
    fn modules_come_after_those_they_use() {
        let modules = modules();
        for (i, module) in modules.iter().enumerate() {
            for used in module.uses {
                let position = modules
                    .iter()
                    .position(|m| m.name == *used)
                    .expect("a known module");
                assert!(
                    position < i,
                    "`{}` uses `{used}`, which comes after it",
                    module.name
                );
            }
        }
    }

    #[test]
    fn lines_fit_the_column_limit() {
        for file in generate(&modules()) {
            for (n, line) in file.contents.lines().enumerate() {
                assert!(
                    line.chars().count() <= 120,
                    "{}:{}: over 120 columns",
                    file.name,
                    n + 1
                );
            }
        }
    }

    #[test]
    fn the_hash_ignores_comments() {
        let mut modules = modules();
        let before = layout_hash(&modules, &modules[1]);
        if let Item::Struct(layout) = &mut modules[1].items[1] {
            layout.doc.push("Another line.");
        }
        assert_eq!(layout_hash(&modules, &modules[1]), before);
    }

    #[test]
    fn the_hash_follows_used_modules() {
        let mut modules = modules();
        let before = layout_hash(&modules, &modules[1]);
        if let Item::Struct(layout) = &mut modules[0].items[2] {
            layout.fields[0].offset += 4;
        }
        assert_ne!(layout_hash(&modules, &modules[1]), before);
    }
}
