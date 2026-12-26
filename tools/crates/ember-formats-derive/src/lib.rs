// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lib.rs
// Brief: The derives behind ember-formats' layouts (D-67): `CppLayout` on `#[repr(C)]` structs
//        with named fields, `CppEnum` on fieldless `#[repr(u8|u16|u32)]` enums. Each implements
//        ember_formats::layout's traits with the type's name, doc comments, size, alignment and
//        fields (C++ type and offset) or variants, which `ember-cook codegen` turns into C++.
//
//   /// Every cooked file starts with this.
//   #[repr(C)]
//   #[derive(Clone, Copy, NoUninit, CheckedBitPattern, CppLayout)]
//   #[cpp(format = "Package", magic = "EPKG", version = 1)]   // only on a format's own header
//   pub struct PackageHeader { pub file: FileHeader, pub entry_count: u32, ... }
//
// Sizes and offsets come from the compiler (size_of, offset_of!), never from the macro, so the
// description cannot drift from the Rust layout; the generated C++ static_asserts the same values.
// ================================================================================================

use proc_macro::TokenStream;
use proc_macro2::TokenStream as TokenStream2;
use quote::quote;
use syn::{
    Attribute, Data, DeriveInput, Error, Expr, Fields, Lit, LitStr, Meta, parse_macro_input,
};

/// `#[derive(CppLayout)]`: a `#[repr(C)]` (or `#[repr(transparent)]`) struct with named fields.
#[proc_macro_derive(CppLayout, attributes(cpp))]
pub fn derive_cpp_layout(input: TokenStream) -> TokenStream {
    let input = parse_macro_input!(input as DeriveInput);
    expand_layout(&input)
        .unwrap_or_else(Error::into_compile_error)
        .into()
}

/// `#[derive(CppEnum)]`: a fieldless `#[repr(u8)]`, `#[repr(u16)]` or `#[repr(u32)]` enum.
#[proc_macro_derive(CppEnum, attributes(cpp))]
pub fn derive_cpp_enum(input: TokenStream) -> TokenStream {
    let input = parse_macro_input!(input as DeriveInput);
    expand_enum(&input)
        .unwrap_or_else(Error::into_compile_error)
        .into()
}

/// The `#[repr(...)]` words on an item.
fn reprs(attrs: &[Attribute]) -> syn::Result<Vec<String>> {
    let mut out = Vec::new();
    for attr in attrs.iter().filter(|a| a.path().is_ident("repr")) {
        attr.parse_nested_meta(|meta| {
            if let Some(ident) = meta.path.get_ident() {
                out.push(ident.to_string());
            }
            Ok(())
        })?;
    }
    Ok(out)
}

/// The item's `///` lines, each without the one space rustdoc puts after the slashes.
fn docs(attrs: &[Attribute]) -> Vec<String> {
    attrs
        .iter()
        .filter(|a| a.path().is_ident("doc"))
        .filter_map(|a| match &a.meta {
            Meta::NameValue(nv) => match &nv.value {
                Expr::Lit(lit) => match &lit.lit {
                    Lit::Str(s) => {
                        let text = s.value();
                        Some(
                            text.strip_prefix(' ')
                                .unwrap_or(&text)
                                .trim_end()
                                .to_string(),
                        )
                    }
                    _ => None,
                },
                _ => None,
            },
            _ => None,
        })
        .collect()
}

/// A format's identity: `#[cpp(format = "Package", magic = "EPKG", version = 1)]`.
struct FormatAttr {
    format: LitStr,
    magic: LitStr,
    version: u16,
}

fn format_attr(input: &DeriveInput) -> syn::Result<Option<FormatAttr>> {
    let mut format = None;
    let mut magic = None;
    let mut version = None;

    for attr in input.attrs.iter().filter(|a| a.path().is_ident("cpp")) {
        attr.parse_nested_meta(|meta| {
            if meta.path.is_ident("format") {
                format = Some(meta.value()?.parse::<LitStr>()?);
            } else if meta.path.is_ident("magic") {
                let lit = meta.value()?.parse::<LitStr>()?;
                let text = lit.value();
                if text.len() != 4 || !text.bytes().all(|b| b.is_ascii_alphanumeric()) {
                    return Err(meta.error("magic must be four ASCII letters or digits"));
                }
                magic = Some(lit);
            } else if meta.path.is_ident("version") {
                let lit = meta.value()?.parse::<syn::LitInt>()?;
                let value = lit.base10_parse::<u16>()?;
                if value == 0 {
                    return Err(meta.error("versions start at 1"));
                }
                version = Some(value);
            } else {
                return Err(meta.error("expected `format`, `magic` or `version`"));
            }
            Ok(())
        })?;
    }

    match (format, magic, version) {
        (None, None, None) => Ok(None),
        (Some(format), Some(magic), Some(version)) => Ok(Some(FormatAttr {
            format,
            magic,
            version,
        })),
        _ => Err(Error::new_spanned(
            &input.ident,
            "#[cpp(...)] needs all of `format`, `magic` and `version`",
        )),
    }
}

fn expand_layout(input: &DeriveInput) -> syn::Result<TokenStream2> {
    let repr = reprs(&input.attrs)?;
    if !repr.iter().any(|r| r == "C" || r == "transparent") {
        return Err(Error::new_spanned(
            &input.ident,
            "CppLayout needs #[repr(C)] or #[repr(transparent)]: Rust's own layout is not C++'s",
        ));
    }
    if !input.generics.params.is_empty() {
        return Err(Error::new_spanned(
            &input.generics,
            "CppLayout types cannot be generic",
        ));
    }

    let Data::Struct(data) = &input.data else {
        return Err(Error::new_spanned(
            &input.ident,
            "CppLayout is for structs (CppEnum for enums)",
        ));
    };
    let Fields::Named(fields) = &data.fields else {
        return Err(Error::new_spanned(
            &input.ident,
            "CppLayout needs named fields: C++ needs a name for each",
        ));
    };

    let ident = &input.ident;
    let name = ident.to_string();
    let doc = docs(&input.attrs);

    let field_exprs = fields.named.iter().map(|field| {
        let field_ident = field.ident.as_ref().expect("named field");
        let field_name = field_ident.to_string();
        let field_doc = docs(&field.attrs);
        let ty = &field.ty;
        quote! {
            ::ember_formats::layout::Field {
                name: #field_name,
                doc: ::std::vec![#(#field_doc),*],
                ty: <#ty as ::ember_formats::layout::CppType>::cpp_type(),
                offset: ::core::mem::offset_of!(#ident, #field_ident),
                size: ::core::mem::size_of::<#ty>(),
            }
        }
    });

    let format = match format_attr(input)? {
        None => quote! { ::core::option::Option::None },
        Some(FormatAttr {
            format,
            magic,
            version,
        }) => {
            let magic_bytes = magic.value().into_bytes();
            quote! {
                ::core::option::Option::Some(::ember_formats::layout::FormatId {
                    name: #format,
                    magic: [#(#magic_bytes),*],
                    version: #version,
                })
            }
        }
    };

    Ok(quote! {
        impl ::ember_formats::layout::CppType for #ident {
            fn cpp_type() -> ::ember_formats::layout::CppTypeRef {
                ::ember_formats::layout::CppTypeRef::Named(#name)
            }
        }

        impl ::ember_formats::layout::CppLayout for #ident {
            fn layout() -> ::ember_formats::layout::StructLayout {
                ::ember_formats::layout::StructLayout {
                    name: #name,
                    doc: ::std::vec![#(#doc),*],
                    size: ::core::mem::size_of::<#ident>(),
                    align: ::core::mem::align_of::<#ident>(),
                    fields: ::std::vec![#(#field_exprs),*],
                    format: #format,
                }
            }
        }
    })
}

fn expand_enum(input: &DeriveInput) -> syn::Result<TokenStream2> {
    let repr = reprs(&input.attrs)?;
    let Some(underlying) = repr
        .iter()
        .find(|r| matches!(r.as_str(), "u8" | "u16" | "u32"))
    else {
        return Err(Error::new_spanned(
            &input.ident,
            "CppEnum needs #[repr(u8)], #[repr(u16)] or #[repr(u32)]: the C++ enum's underlying type",
        ));
    };

    let Data::Enum(data) = &input.data else {
        return Err(Error::new_spanned(
            &input.ident,
            "CppEnum is for enums (CppLayout for structs)",
        ));
    };

    let ident = &input.ident;
    let name = ident.to_string();
    let doc = docs(&input.attrs);

    let mut variants = Vec::new();
    for variant in &data.variants {
        if !matches!(variant.fields, Fields::Unit) {
            return Err(Error::new_spanned(
                variant,
                "CppEnum variants carry no data",
            ));
        }
        let variant_ident = &variant.ident;
        let variant_name = variant_ident.to_string();
        let variant_doc = docs(&variant.attrs);
        variants.push(quote! {
            ::ember_formats::layout::Variant {
                name: #variant_name,
                doc: ::std::vec![#(#variant_doc),*],
                value: #ident::#variant_ident as u64,
            }
        });
    }

    Ok(quote! {
        impl ::ember_formats::layout::CppType for #ident {
            fn cpp_type() -> ::ember_formats::layout::CppTypeRef {
                ::ember_formats::layout::CppTypeRef::Named(#name)
            }
        }

        impl ::ember_formats::layout::CppEnum for #ident {
            fn layout() -> ::ember_formats::layout::EnumLayout {
                ::ember_formats::layout::EnumLayout {
                    name: #name,
                    doc: ::std::vec![#(#doc),*],
                    underlying: #underlying,
                    size: ::core::mem::size_of::<#ident>(),
                    variants: ::std::vec![#(#variants),*],
                }
            }
        }
    })
}
