// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: rules.rs
// Brief: The lint rules: banned headers, `double`, #ifdef on EMBER_* macros.
// ================================================================================================

//! The lint rules (see .claude/rules/cpp-style.md). Each finding is reported in GCC's
//! `file:line:col: error: message` format so editors and CI problem matchers pick it up.
//!
//! Suppress one line with a comment: `// ember-lint: allow(<rule>)`.

use crate::lexer;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Finding {
    pub line: usize,   // 1-based
    pub column: usize, // 1-based
    pub rule: &'static str,
    pub message: String,
}

/// Headers engine code must not include (allocating containers, iostreams, <cmath>, ...).
const BANNED_HEADERS: &[(&str, &str)] = &[
    ("cmath", "use ember::math"),
    ("math.h", "use ember::math"),
    ("iostream", "use ember::log"),
    ("istream", "use ember::log"),
    ("ostream", "use ember::log"),
    ("sstream", "use ember::log / snprintf"),
    ("fstream", "use ember::sys::fs"),
    ("vector", "use ember::Array / FixedArray"),
    ("string", "use ember::FixedString / std::string_view"),
    ("map", "use ember::HashMap"),
    ("unordered_map", "use ember::HashMap"),
    ("set", "use ember::HashMap"),
    ("unordered_set", "use ember::HashMap"),
    ("list", "use ember::IntrusiveList"),
    ("forward_list", "use ember::IntrusiveList"),
    ("deque", "use ember::RingBuffer"),
    ("queue", "use ember::RingBuffer"),
    ("stack", "use ember::FixedArray"),
    ("functional", "use function pointers or templates"),
    ("regex", "not available in engine code"),
    ("exception", "Ember builds without exceptions"),
    ("stdexcept", "Ember builds without exceptions"),
    ("typeinfo", "Ember builds without RTTI"),
    ("thread", "use ember::sys::Thread"),
    ("mutex", "use ember::sys::Mutex"),
    ("condition_variable", "use ember::sys::Semaphore"),
    ("future", "use ember::sys threads and semaphores"),
];

/// Headers that only the PC `sys` layer may include (it implements ember::sys with them).
const PC_SYS_ONLY: &[&str] = &["thread", "mutex", "condition_variable"];

pub struct FileContext<'a> {
    /// Path relative to the repository root, with `/` separators.
    pub path: &'a str,
}

pub fn check(context: &FileContext<'_>, source: &str) -> Vec<Finding> {
    let stripped = lexer::strip(source);
    let mut findings = Vec::new();
    for (index, line) in stripped.code.lines().enumerate() {
        let comment = stripped
            .line_comments
            .get(index)
            .map(String::as_str)
            .unwrap_or("");
        let mut report = |column: usize, rule: &'static str, message: String| {
            if !comment.contains(&format!("ember-lint: allow({rule})")) {
                findings.push(Finding {
                    line: index + 1,
                    column: column + 1,
                    rule,
                    message,
                });
            }
        };
        if line.trim_start().starts_with('#') {
            check_include(context, source_line(source, index), &mut report);
        }
        check_config_macros(line, &mut report);
        check_double(line, &mut report);
    }
    findings
}

fn source_line(source: &str, index: usize) -> &str {
    source.lines().nth(index).unwrap_or("")
}

/// Checks `#include <header>` against the banned list. Reads the raw source line; a commented-out
/// include never reaches here because the caller skips lines whose code part has no `#`.
fn check_include(
    context: &FileContext<'_>,
    raw_line: &str,
    report: &mut impl FnMut(usize, &'static str, String),
) {
    let trimmed = raw_line.trim_start();
    let Some(rest) = trimmed.strip_prefix('#') else {
        return;
    };
    let rest = rest.trim_start();
    let Some(rest) = rest.strip_prefix("include") else {
        return;
    };
    let rest = rest.trim_start();
    let Some(rest) = rest.strip_prefix('<') else {
        return;
    };
    let Some(end) = rest.find('>') else { return };
    let header = &rest[..end];
    let column = raw_line.find('<').unwrap_or(0);
    if let Some((_, advice)) = BANNED_HEADERS.iter().find(|(name, _)| *name == header) {
        if PC_SYS_ONLY.contains(&header) && context.path.starts_with("engine/pc/sys/") {
            return;
        }
        report(
            column,
            "banned-header",
            format!("<{header}> is banned in engine code: {advice}"),
        );
    }
}

/// EMBER_* configuration macros are always 0 or 1: test them with #if, never #ifdef/defined().
fn check_config_macros(line: &str, report: &mut impl FnMut(usize, &'static str, String)) {
    let trimmed = line.trim_start();
    let offset = line.len() - trimmed.len();
    for directive in ["#ifdef", "#ifndef"] {
        if let Some(rest) = trimmed.strip_prefix(directive)
            && rest.trim_start().starts_with("EMBER_")
        {
            report(
                offset,
                "config-macro",
                format!(
                    "{directive} on an EMBER_* macro: these are always 0 or 1, test them with #if"
                ),
            );
        }
    }
    if trimmed.starts_with('#') {
        let mut search = 0;
        while let Some(pos) = line[search..].find("defined") {
            let at = search + pos;
            let after = line[at + "defined".len()..].trim_start();
            let after = after.strip_prefix('(').unwrap_or(after).trim_start();
            if after.starts_with("EMBER_") {
                report(
                    at,
                    "config-macro",
                    "defined() on an EMBER_* macro: these are always 0 or 1, test them with #if"
                        .to_string(),
                );
            }
            search = at + "defined".len();
        }
    }
}

/// `double` is software-emulated on the EE: no `double` keyword, no unsuffixed float literals.
fn check_double(line: &str, report: &mut impl FnMut(usize, &'static str, String)) {
    let bytes = line.as_bytes();
    let mut i = 0;
    while i < bytes.len() {
        let c = bytes[i];
        if c.is_ascii_alphabetic() || c == b'_' {
            let start = i;
            while i < bytes.len() && (bytes[i].is_ascii_alphanumeric() || bytes[i] == b'_') {
                i += 1;
            }
            if &line[start..i] == "double" {
                report(
                    start,
                    "double",
                    "`double` is software-emulated on the EE; use f32".to_string(),
                );
            }
            continue;
        }
        let starts_number = c.is_ascii_digit()
            || (c == b'.'
                && bytes.get(i + 1).is_some_and(u8::is_ascii_digit)
                && !preceded_by_identifier(bytes, i));
        if starts_number {
            let start = i;
            i += 1;
            while i < bytes.len() {
                let ch = bytes[i];
                let exponent_sign =
                    (ch == b'+' || ch == b'-') && matches!(bytes[i - 1], b'e' | b'E' | b'p' | b'P');
                if ch.is_ascii_alphanumeric()
                    || ch == b'.'
                    || ch == b'\''
                    || ch == b'_'
                    || exponent_sign
                {
                    i += 1;
                } else {
                    break;
                }
            }
            let literal = &line[start..i];
            if is_double_literal(literal) {
                report(
                    start,
                    "double",
                    format!("`{literal}` is a double literal; add the f suffix (`{literal}f`)"),
                );
            }
            continue;
        }
        i += 1;
    }
}

fn preceded_by_identifier(bytes: &[u8], i: usize) -> bool {
    i > 0 && (bytes[i - 1].is_ascii_alphanumeric() || bytes[i - 1] == b'_')
}

fn is_double_literal(literal: &str) -> bool {
    let lower = literal.to_ascii_lowercase();
    let is_hex = lower.starts_with("0x");
    let floating = if is_hex {
        lower.contains('.') || lower.contains('p')
    } else {
        lower.contains('.') || lower.contains('e')
    };
    if !floating {
        return false;
    }
    // Float suffixes: f, F (and f16/f32 style extensions). `l`/`L` is long double, also banned.
    !(lower.ends_with('f') || lower.ends_with("f32") || lower.ends_with("f16"))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn lint(path: &str, source: &str) -> Vec<&'static str> {
        check(&FileContext { path }, source)
            .into_iter()
            .map(|f| f.rule)
            .collect()
    }

    #[test]
    fn banned_headers() {
        assert_eq!(
            lint("engine/a.cpp", "#include <vector>\n"),
            ["banned-header"]
        );
        assert_eq!(
            lint("engine/a.cpp", "#  include <cmath>\n"),
            ["banned-header"]
        );
        assert!(lint("engine/a.cpp", "#include <algorithm>\n#include <span>\n").is_empty());
        assert!(lint("engine/a.cpp", "#include \"vector\"\n").is_empty());
        assert!(lint("engine/a.cpp", "// #include <vector>\n").is_empty());
    }

    #[test]
    fn threading_headers_only_in_pc_sys() {
        assert_eq!(
            lint("engine/sys/thread.cpp", "#include <thread>\n"),
            ["banned-header"]
        );
        assert!(lint("engine/pc/sys/thread.cpp", "#include <thread>\n").is_empty());
        assert_eq!(
            lint("engine/pc/sys/thread.cpp", "#include <vector>\n"),
            ["banned-header"]
        );
    }

    #[test]
    fn config_macros_use_if() {
        assert_eq!(lint("e.h", "#ifdef EMBER_PLATFORM_PS2\n"), ["config-macro"]);
        assert_eq!(lint("e.h", "#ifndef EMBER_ENABLE_LOG\n"), ["config-macro"]);
        assert_eq!(
            lint("e.h", "#if defined(EMBER_BUILD_DEBUG)\n"),
            ["config-macro"]
        );
        assert_eq!(
            lint("e.h", "#elif defined EMBER_BUILD_DEBUG\n"),
            ["config-macro"]
        );
        assert!(
            lint(
                "e.h",
                "#if EMBER_PLATFORM_PS2\n#ifdef __clang__\n#if defined(_EE)\n"
            )
            .is_empty()
        );
    }

    #[test]
    fn double_keyword_and_literals() {
        assert_eq!(lint("a.cpp", "double x;\n"), ["double"]);
        assert_eq!(lint("a.cpp", "float x = 1.0;\n"), ["double"]);
        assert_eq!(lint("a.cpp", "float x = .5;\n"), ["double"]);
        assert_eq!(lint("a.cpp", "float x = 1e3;\n"), ["double"]);
        assert_eq!(
            lint("a.cpp", "long double x = 1.0L;\n"),
            ["double", "double"]
        );
        assert!(lint("a.cpp", "float x = 1.0f; float y = .5F; float z = 1e-3f;\n").is_empty());
        assert!(lint("a.cpp", "int a = 0x1e3; int b = 10; auto c = obj.member;\n").is_empty());
        assert!(lint("a.cpp", "int n = 1'000'000;\n").is_empty());
        assert!(lint("a.cpp", "const char* s = \"1.0 double\"; // 2.0 double\n").is_empty());
        assert!(lint("a.cpp", "f(1.0 / 60.0); // ember-lint: allow(double)\n").is_empty());
    }
}
