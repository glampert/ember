// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: layout.rs
// Brief: How a cooked format's layouts describe themselves to the C++ generator (D-67). The
//        derives (ember-formats-derive) implement CppLayout and CppEnum; CppType names a field's
//        C++ type, implemented here for the scalars and arrays and by the derives for the rest.
// ================================================================================================

/// A field's type as C++ spells it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum CppTypeRef {
    /// One of `engine/types.hpp`'s sized types (`u32`, `s16`, `f32`, ...).
    Scalar(&'static str),
    /// A struct or enum generated from another layout.
    Named(&'static str),
    /// `T name[N]`.
    Array(Box<CppTypeRef>, usize),
}

impl CppTypeRef {
    /// The element type's spelling (an array's innermost element).
    pub fn base(&self) -> &'static str {
        match self {
            CppTypeRef::Scalar(name) | CppTypeRef::Named(name) => name,
            CppTypeRef::Array(element, _) => element.base(),
        }
    }

    /// The `[N]...` that follows the field's name (empty for a non-array).
    pub fn extents(&self) -> String {
        match self {
            CppTypeRef::Scalar(_) | CppTypeRef::Named(_) => String::new(),
            CppTypeRef::Array(element, len) => format!("[{len}]{}", element.extents()),
        }
    }

    /// The generated type this one depends on, if any.
    pub fn named(&self) -> Option<&'static str> {
        match self {
            CppTypeRef::Scalar(_) => None,
            CppTypeRef::Named(name) => Some(name),
            CppTypeRef::Array(element, _) => element.named(),
        }
    }
}

/// A Rust type that has a C++ spelling.
pub trait CppType {
    fn cpp_type() -> CppTypeRef;
}

macro_rules! scalar {
    ($($rust:ty => $cpp:literal),* $(,)?) => {
        $(impl CppType for $rust {
            fn cpp_type() -> CppTypeRef {
                CppTypeRef::Scalar($cpp)
            }
        })*
    };
}

// The engine's names (engine/types.hpp): signed types are sN, not iN.
scalar! {
    u8 => "u8", u16 => "u16", u32 => "u32", u64 => "u64",
    i8 => "s8", i16 => "s16", i32 => "s32", i64 => "s64",
    f32 => "f32",
}

impl<T: CppType, const N: usize> CppType for [T; N] {
    fn cpp_type() -> CppTypeRef {
        CppTypeRef::Array(Box::new(T::cpp_type()), N)
    }
}

/// A format's identity, from `#[cpp(format = "...", magic = "....", version = N)]` on its header.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FormatId {
    /// The name the C++ constants take: `k<name>Magic`, `k<name>Version`, `k<name>LayoutHash`.
    pub name: &'static str,
    /// The first four bytes of the file, in file order (`make_4cc`).
    pub magic: [u8; 4],
    pub version: u16,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Field {
    pub name: &'static str,
    pub doc: Vec<&'static str>,
    pub ty: CppTypeRef,
    pub offset: usize,
    pub size: usize,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct StructLayout {
    pub name: &'static str,
    pub doc: Vec<&'static str>,
    pub size: usize,
    pub align: usize,
    pub fields: Vec<Field>,
    pub format: Option<FormatId>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Variant {
    pub name: &'static str,
    pub doc: Vec<&'static str>,
    pub value: u64,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct EnumLayout {
    pub name: &'static str,
    pub doc: Vec<&'static str>,
    /// `u8`, `u16` or `u32`: the enum's `#[repr]` and the C++ enum's underlying type.
    pub underlying: &'static str,
    pub size: usize,
    pub variants: Vec<Variant>,
}

/// A `#[repr(C)]` struct, `#[derive(CppLayout)]`.
pub trait CppLayout: CppType {
    fn layout() -> StructLayout;
}

/// A fieldless `#[repr(uN)]` enum, `#[derive(CppEnum)]`.
pub trait CppEnum: CppType {
    fn layout() -> EnumLayout;
}

/// One generated declaration.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Item {
    Struct(StructLayout),
    Enum(EnumLayout),
}

impl Item {
    pub fn of_struct<T: CppLayout>() -> Self {
        Item::Struct(T::layout())
    }

    pub fn of_enum<T: CppEnum>() -> Self {
        Item::Enum(T::layout())
    }

    pub fn name(&self) -> &'static str {
        match self {
            Item::Struct(layout) => layout.name,
            Item::Enum(layout) => layout.name,
        }
    }
}

/// A `constexpr` the header carries, from a Rust constant of the same value.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Constant {
    /// The C++ name (`kSectorBytes`).
    pub name: &'static str,
    /// One of the scalar spellings (`u32`).
    pub ty: &'static str,
    pub value: u64,
    pub doc: &'static [&'static str],
}

/// One Rust module of layouts, generated as one C++ header of the same name.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Module {
    /// The Rust module's and the header's name: `package` is `package.rs` and `package.hpp`.
    pub name: &'static str,
    /// The header banner's Brief, one entry a line (the generator indents the continuations).
    pub brief: &'static [&'static str],
    /// Other modules whose types this one uses, by name.
    pub uses: &'static [&'static str],
    pub constants: Vec<Constant>,
    /// In declaration order: a type comes after those it uses.
    pub items: Vec<Item>,
}
