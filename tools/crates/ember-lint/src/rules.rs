// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: rules.rs
// Brief: The lint rules: banned headers, `double`, #ifdef on EMBER_* macros, raw allocation,
//        parenthesized constructor initializers, C float parsing, clock reads outside ember::time,
//        EE kernel thread/semaphore/interrupt calls outside ember::sys, IOP module loading outside
//        the module manager, file calls outside ember::sys::fs.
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
    ("semaphore", "use ember::sys::Semaphore"),
    ("pthread.h", "use ember::sys::Thread"),
    ("future", "use ember::sys threads and semaphores"),
    ("chrono", "use ember::time"),
    ("ctime", "use ember::time"),
];

/// ps2sdk's graphics libraries and register-packing headers: Ember encodes GS registers, GIF tags,
/// VIFcodes and DMA tags itself (`engine/ps2/gfx/`, D-55) and kicks DMA with `gfx::dma`. Their
/// macros leave arguments unparenthesized (`VU_GS_PRIM` lost ABE) or mask signed fields
/// (`GS_SET_DIMX`). Register addresses (`ee_regs.h`) stay allowed.
const GFX_SDK_HEADERS: &[&str] = &[
    "graph.h",
    "graph_vram.h",
    "draw.h",
    "draw2d.h",
    "draw3d.h",
    "draw_types.h",
    "draw_tests.h",
    "draw_blending.h",
    "draw_buffers.h",
    "draw_dithering.h",
    "draw_fog.h",
    "draw_primitives.h",
    "draw_sampling.h",
    "packet.h",
    "packet2.h",
    "packet2_chain.h",
    "packet2_types.h",
    "packet2_utils.h",
    "packet2_vif.h",
    "dma.h",
    "dma_tags.h",
    "gif_tags.h",
    "gif_registers.h",
    "gs_gp.h",
    "gs_psm.h",
    "gs_privileged.h",
    "vif_codes.h",
    "vif_registers.h",
];

/// Headers that only the PC `sys` layer may include (it implements ember::sys with them).
/// `engine/sys/thread.hpp` may include them too: its PC classes hold the standard objects.
const PC_SYS_PATHS: &[&str] = &["engine/pc/sys/", "engine/sys/thread.hpp"];
const PC_SYS_ONLY: &[&str] = &[
    "thread",
    "mutex",
    "condition_variable",
    "semaphore",
    "pthread.h",
    "chrono",
];

/// C allocation functions engine code must not call: allocation goes through mem:: with a tag.
const RAW_ALLOCATORS: &[&str] = &[
    "malloc",
    "calloc",
    "realloc",
    "reallocf",
    "free",
    "aligned_alloc",
    "posix_memalign",
    "memalign",
    "valloc",
    "pvalloc",
];

/// C library float parsing, which goes through `double`: use ember::parse_f32 (float_conv.hpp).
const FLOAT_PARSERS: &[&str] = &["strtod", "strtof", "strtold", "atof"];

/// Clock reads and ps2sdk's timer conversions (TimerUSec2BusClock wraps at 30 s): engine code
/// reads and converts time with ember::time.
const CLOCK_FUNCTIONS: &[&str] = &[
    "GetTimerSystemTime",
    "iGetTimerSystemTime",
    "TimerUSec2BusClock",
    "TimerBusClock2USec",
    "clock_gettime",
    "clock_gettime_nsec_np",
    "mach_absolute_time",
    "QueryPerformanceCounter",
];

/// ember::time's platform sources: the only readers of the OS and ps2sdk clocks.
const CLOCK_ALLOWED: &[&str] = &["engine/ps2/time/", "engine/pc/time/"];

/// EE kernel threads, semaphores, interrupt handlers, alarms and libgraph's spinning vsync wait:
/// ember::sys wraps them (thread.hpp, ps2/sys/interrupt.hpp) in engine/ps2/sys/ only. The
/// wrappers count INTC handlers per line, which needs them to be the only ones.
const THREAD_FUNCTIONS: &[&str] = &[
    "CreateThread",
    "StartThread",
    "DeleteThread",
    "TerminateThread",
    "ExitThread",
    "ExitDeleteThread",
    "ChangeThreadPriority",
    "CreateSema",
    "DeleteSema",
    "WaitSema",
    "WaitSemaEx",
    "PollSema",
    "SignalSema",
    "iSignalSema",
    "AddIntcHandler",
    "AddIntcHandler2",
    "RemoveIntcHandler",
    "EnableIntc",
    "DisableIntc",
    "DelayThread",
    "SleepThread",
    "WakeupThread",
    "SetAlarm",
    "SetTimerAlarm",
    "ReleaseTimerAlarm",
    "graph_wait_vsync",
];
const THREAD_ALLOWED: &[&str] = &["engine/ps2/sys/"];

/// IOP resets, module loading, loader patches and the module list: only the module manager
/// (iop.md, D-46). Subsystems ask it for drivers with `require()`.
const IOP_FUNCTIONS: &[&str] = &[
    "SifIopReset",
    "SifIopReboot",
    "SifIopRebootBuffer",
    "SifIopSync",
    "SifExecModuleBuffer",
    "SifLoadStartModule",
    "SifLoadModule",
    "SifLoadModuleBuffer",
    "sbv_patch_enable_lmb",
    "sbv_patch_disable_prefix_check",
    "sbv_patch_fileio",
    "sbv_patch_user_mem_clear",
    "smod_get_next_mod",
    "smod_get_mod_by_name",
    "fileXioSetRWBufferSize",
];
const IOP_ALLOWED: &[&str] = &["engine/ps2/sys/iop/"];

/// File calls: only ember::sys::fs (system.md §3, D-47). Names nothing else uses; the generic
/// C names (`remove`, `rename`, `unlink`, `open`) only when `std::` or `::` qualifies them, since
/// engine types have members called that. Any `fio*`/`fileXio*` call counts too, except the
/// driver setup the module manager owns, and any libcdvd `sceCd*` call (the disc device).
const FS_FUNCTIONS: &[&str] = &[
    "fopen", "freopen", "fdopen", "opendir", "readdir", "closedir", "mkdir", "rmdir", "lseek",
    "lseek64",
];
const FS_QUALIFIED_FUNCTIONS: &[&str] = &["remove", "rename", "unlink", "open"];
const FS_SETUP_FUNCTIONS: &[&str] = &["fileXioInit", "fileXioExit", "fileXioSetRWBufferSize"];
const FS_ALLOWED: &[&str] = &["engine/sys/fs/", "engine/ps2/sys/fs/", "engine/pc/sys/fs/"];

/// Pad and keyboard driver calls: only ember::sys::input (system.md §5, D-50). libpad's `pad*`
/// and libkbd's `PS2Kbd*` calls, a lower-case prefix followed by an upper-case letter.
const INPUT_PREFIXES: &[&str] = &["pad", "PS2Kbd"];
const INPUT_ALLOWED: &[&str] = &["engine/ps2/sys/input/"];

/// The heap's own implementation: the only place that may allocate raw (D-34).
const RAW_ALLOCATION_ALLOWED: &[&str] = &["engine/mem/", "engine/ps2/mem/", "engine/pc/mem/"];

pub struct FileContext<'a> {
    /// Path relative to the repository root, with `/` separators.
    pub path: &'a str,
}

pub fn check(context: &FileContext<'_>, source: &str) -> Vec<Finding> {
    let stripped = lexer::strip(source);
    let mut findings = Vec::new();
    let mut initializer_lists = InitializerLists::default();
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
        check_float_parsing(line, &mut report);
        if !CLOCK_ALLOWED
            .iter()
            .any(|dir| context.path.starts_with(dir))
        {
            check_clock_calls(line, &mut report);
        }
        if !THREAD_ALLOWED
            .iter()
            .any(|dir| context.path.starts_with(dir))
        {
            check_thread_calls(line, &mut report);
        }
        if !IOP_ALLOWED.iter().any(|dir| context.path.starts_with(dir)) {
            check_iop_calls(line, &mut report);
        }
        if !FS_ALLOWED.iter().any(|dir| context.path.starts_with(dir)) {
            check_fs_calls(line, &mut report);
        }
        if !INPUT_ALLOWED
            .iter()
            .any(|dir| context.path.starts_with(dir))
        {
            check_input_calls(line, &mut report);
        }
        initializer_lists.check(line, &mut report);
        // `#include <new>` names a header, not an allocation; a `#define` is still checked.
        let is_include = line
            .trim_start()
            .strip_prefix('#')
            .is_some_and(|directive| directive.trim_start().starts_with("include"));
        if !is_include
            && !RAW_ALLOCATION_ALLOWED
                .iter()
                .any(|dir| context.path.starts_with(dir))
        {
            check_raw_allocation(line, &mut report);
        }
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
    if GFX_SDK_HEADERS.contains(&header) {
        report(
            column,
            "gfx-sdk",
            format!(
                "<{header}> is banned: use Ember's encoders and gfx::dma (engine/ps2/gfx/, D-55)"
            ),
        );
        return;
    }
    if let Some((_, advice)) = BANNED_HEADERS.iter().find(|(name, _)| *name == header) {
        if PC_SYS_ONLY.contains(&header)
            && PC_SYS_PATHS
                .iter()
                .any(|path| context.path.starts_with(path))
        {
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

/// Calls to any of `names` as free functions (`f(`, `::f(`, `std::f (`). A member function of the
/// same name (`.f(`, `->f(`) is someone else's.
fn find_calls<'a>(line: &'a str, names: &[&str], mut found: impl FnMut(usize, &'a str)) {
    let bytes = line.as_bytes();
    let mut i = 0;
    while i < bytes.len() {
        if !(bytes[i].is_ascii_alphabetic() || bytes[i] == b'_') {
            i += 1;
            continue;
        }
        let start = i;
        while i < bytes.len() && (bytes[i].is_ascii_alphanumeric() || bytes[i] == b'_') {
            i += 1;
        }
        let word = &line[start..i];
        let before = line[..start].trim_end();
        if names.contains(&word)
            && line[i..].trim_start().starts_with('(')
            && !before.ends_with('.')
            && !before.ends_with("->")
        {
            found(start, word);
        }
    }
}

/// strtod/strtof/strtold/atof calls: parse with ember::parse_f32, which is exact and needs no
/// `double`.
fn check_float_parsing(line: &str, report: &mut impl FnMut(usize, &'static str, String)) {
    find_calls(line, FLOAT_PARSERS, |start, word| {
        report(
            start,
            "float-conv",
            format!("`{word}()` goes through double: use ember::parse_f32 (float_conv.hpp)"),
        );
    });
}

/// Clock reads and ps2sdk timer conversions outside ember::time's platform sources.
fn check_clock_calls(line: &str, report: &mut impl FnMut(usize, &'static str, String)) {
    find_calls(line, CLOCK_FUNCTIONS, |start, word| {
        report(
            start,
            "time-api",
            format!("`{word}()`: read and convert time with ember::time (time/time.hpp)"),
        );
    });
}

/// EE kernel thread, semaphore, interrupt and alarm calls outside ember::sys's PS2 sources.
fn check_thread_calls(line: &str, report: &mut impl FnMut(usize, &'static str, String)) {
    find_calls(line, THREAD_FUNCTIONS, |start, word| {
        report(
            start,
            "thread-api",
            format!(
                "`{word}()`: use ember::sys (sys/thread.hpp, ps2/sys/interrupt.hpp) for threads, semaphores, interrupts, alarms and waits"
            ),
        );
    });
}

/// IOP resets, module loads and loader patches outside the module manager.
fn check_iop_calls(line: &str, report: &mut impl FnMut(usize, &'static str, String)) {
    find_calls(line, IOP_FUNCTIONS, |start, word| {
        report(
            start,
            "iop-api",
            format!(
                "`{word}()`: IOP modules are started by sys::iop::ModuleManager (require()); nothing else resets, patches or loads"
            ),
        );
    });
}

/// `pad*`/`PS2Kbd*` driver calls outside the input module.
fn check_input_calls(line: &str, report: &mut impl FnMut(usize, &'static str, String)) {
    let bytes = line.as_bytes();
    let mut i = 0;
    while i < bytes.len() {
        if !(bytes[i].is_ascii_alphabetic() || bytes[i] == b'_') {
            i += 1;
            continue;
        }
        let start = i;
        while i < bytes.len() && (bytes[i].is_ascii_alphanumeric() || bytes[i] == b'_') {
            i += 1;
        }
        let word = &line[start..i];
        let before = line[..start].trim_end();
        let is_driver_call = INPUT_PREFIXES.iter().any(|prefix| {
            word.strip_prefix(prefix)
                .is_some_and(|rest| rest.starts_with(|c: char| c.is_ascii_uppercase()))
        });
        if is_driver_call
            && line[i..].trim_start().starts_with('(')
            && !before.ends_with('.')
            && !before.ends_with("->")
            && !before.ends_with("::")
        {
            report(
                start,
                "input-api",
                format!(
                    "`{word}()`: pads and keyboards go through ember::sys::input (Pads, Keyboard)"
                ),
            );
        }
    }
}

fn check_fs_calls(line: &str, report: &mut impl FnMut(usize, &'static str, String)) {
    let mut flag = |start: usize, word: &str| {
        report(
            start,
            "fs-api",
            format!(
                "`{word}()`: files go through ember::sys::fs (ReadFile, WriteFile, AsyncReader)"
            ),
        );
    };

    find_calls(line, FS_FUNCTIONS, &mut flag);

    // fio*/fileXio*/sceCd*/mc* (libmc) calls: a lower-case prefix followed by an upper-case letter.
    let bytes = line.as_bytes();
    let mut i = 0;
    while i < bytes.len() {
        if !(bytes[i].is_ascii_alphabetic() || bytes[i] == b'_') {
            i += 1;
            continue;
        }
        let start = i;
        while i < bytes.len() && (bytes[i].is_ascii_alphanumeric() || bytes[i] == b'_') {
            i += 1;
        }
        let word = &line[start..i];
        let before = line[..start].trim_end();
        let is_file_api = ["fileXio", "fio", "sceCd", "mc"].iter().any(|prefix| {
            word.strip_prefix(prefix)
                .is_some_and(|rest| rest.starts_with(|c: char| c.is_ascii_uppercase()))
        });
        if is_file_api
            && !FS_SETUP_FUNCTIONS.contains(&word)
            && line[i..].trim_start().starts_with('(')
            && !before.ends_with('.')
            && !before.ends_with("->")
        {
            flag(start, word);
        }
    }

    // std::remove( and ::remove(, never fs::remove( or a member.
    for name in FS_QUALIFIED_FUNCTIONS {
        let mut from = 0;
        while let Some(found) = line[from..].find(name) {
            let start = from + found;
            let end = start + name.len();
            from = end;
            let after_is_call = line[end..].trim_start().starts_with('(');
            let before = &line[..start];
            let Some(qualifier) = before.strip_suffix("::") else {
                continue;
            };
            let global = !qualifier.ends_with(|c: char| c.is_ascii_alphanumeric() || c == '_');
            if after_is_call && (global || qualifier.ends_with("std")) {
                let std_word_start = qualifier.len().saturating_sub(3);
                let is_std = qualifier.ends_with("std")
                    && !qualifier[..std_word_start]
                        .ends_with(|c: char| c.is_ascii_alphanumeric() || c == '_');
                if global || is_std {
                    flag(start, name);
                }
            }
        }
    }
}

/// Constructor initializer lists use braces, which reject narrowing conversions. clang-format
/// (`BreakConstructorInitializers: BeforeComma`) puts one initializer on each line:
///
/// ```text
/// Foo(u32 size)
///     : m_size{ size }
///     , m_data{ nullptr }
/// ```
///
/// A `:` line opens a list when the previous code line ends a signature with `)` or `noexcept`
/// and has no `?` (a ternary's `:` branch is not a list); `,` lines continue it.
#[derive(Default)]
struct InitializerLists {
    in_list: bool,
    /// The previous non-blank code line, trimmed.
    previous: String,
}

impl InitializerLists {
    fn check(&mut self, line: &str, report: &mut impl FnMut(usize, &'static str, String)) {
        let trimmed = line.trim();
        if trimmed.is_empty() {
            return;
        }
        let offset = line.len() - line.trim_start().len();
        let opens = trimmed.strip_prefix(": ").filter(|_| {
            !self.previous.contains('?')
                && (self.previous.ends_with(')') || self.previous.ends_with("noexcept"))
        });
        let continues = trimmed.strip_prefix(", ").filter(|_| self.in_list);
        self.in_list = false;
        if let Some(rest) = opens.or(continues) {
            let name = initializer_name(rest);
            if !name.is_empty() {
                match rest.as_bytes().get(name.len()) {
                    Some(b'(') => {
                        report(
                            offset + 2,
                            "paren-init",
                            format!("initialize `{name}` with braces, not parentheses"),
                        );
                        self.in_list = true;
                    }
                    Some(b'{') => self.in_list = true,
                    _ => {}
                }
            }
        }
        self.previous = trimmed.to_string();
    }
}

/// The member or base name at the start of `text`: `m_size`, `Base`, `detail::Base<T, 4>`.
/// Empty when `text` does not start with one.
fn initializer_name(text: &str) -> &str {
    let bytes = text.as_bytes();
    if bytes
        .first()
        .is_none_or(|&c| !(c.is_ascii_alphabetic() || c == b'_' || c == b':'))
    {
        return "";
    }
    let mut end = 0;
    while end < bytes.len()
        && (bytes[end].is_ascii_alphanumeric() || bytes[end] == b'_' || bytes[end] == b':')
    {
        end += 1;
    }
    if bytes.get(end) != Some(&b'<') {
        return &text[..end];
    }
    let mut depth = 0;
    for (i, &c) in bytes.iter().enumerate().skip(end) {
        match c {
            b'<' => depth += 1,
            b'>' => {
                depth -= 1;
                if depth == 0 {
                    return &text[..=i];
                }
            }
            b'(' | b')' | b'{' | b'}' | b';' => return "",
            _ => {}
        }
    }
    ""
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

/// Engine code allocates through mem::alloc/create with a tag (memory.md, D-34). Flags new and delete
/// expressions, `operator new`/`operator delete` calls, and calls of the C allocation functions
/// that are unqualified, `::` or `std::` qualified. Allowed: placement new (`new (ptr) T`), deleted
/// functions (`= delete`), member calls (`pool.free(h)`), other namespaces (`mem::free(p)`) and
/// declarations (`void free(Handle h);`, where a type precedes the name).
fn check_raw_allocation(line: &str, report: &mut impl FnMut(usize, &'static str, String)) {
    let bytes = line.as_bytes();
    let mut i = 0;
    while i < bytes.len() {
        let c = bytes[i];
        if !(c.is_ascii_alphabetic() || c == b'_') {
            i += 1;
            continue;
        }
        let start = i;
        while i < bytes.len() && (bytes[i].is_ascii_alphanumeric() || bytes[i] == b'_') {
            i += 1;
        }
        let word = &line[start..i];
        let before = line[..start].trim_end();
        let after = line[i..].trim_start();
        let after_operator = before.ends_with("operator")
            && !before[..before.len() - "operator".len()]
                .ends_with(|ch: char| ch.is_ascii_alphanumeric() || ch == '_');

        match word {
            "new" => {
                let placement = after.starts_with('(') && !after_operator && {
                    let inside = &after[1..after.find(')').unwrap_or(after.len())];
                    !inside.contains("nothrow")
                };
                if !placement {
                    report(
                        start,
                        "raw-allocation",
                        "raw `new`: allocate with mem::create/make_unique and a mem::Tag"
                            .to_string(),
                    );
                }
            }
            "delete" => {
                if !before.ends_with('=') {
                    report(
                        start,
                        "raw-allocation",
                        "raw `delete`: free with mem::destroy (or a mem::UniquePtr)".to_string(),
                    );
                }
            }
            name if RAW_ALLOCATORS.contains(&name) && after.starts_with('(') => {
                let unqualified_call = match before.strip_suffix("::") {
                    // `::free(` or `std::free(`; any other namespace is someone else's function.
                    Some(scope) => {
                        let scope = scope.trim_end();
                        scope.is_empty()
                            || scope.ends_with("std")
                                && !scope[..scope.len() - 3]
                                    .ends_with(|ch: char| ch.is_ascii_alphanumeric() || ch == '_')
                            || !scope.ends_with(|ch: char| ch.is_ascii_alphanumeric() || ch == '_')
                    }
                    // A call follows punctuation or `return`; a declaration follows its type.
                    None => {
                        !before.ends_with("->")
                            && (before.is_empty()
                                || before.ends_with("return")
                                || before.ends_with(|ch: char| "(,=;{}!&|?:+-*/<>[".contains(ch)))
                    }
                };
                if unqualified_call {
                    report(
                        start,
                        "raw-allocation",
                        format!("`{name}()`: allocate through mem::alloc/free with a mem::Tag"),
                    );
                }
            }
            _ => {}
        }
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
    fn graphics_sdk_headers() {
        for header in [
            "graph.h",
            "draw.h",
            "packet2.h",
            "dma.h",
            "gif_tags.h",
            "gs_gp.h",
            "vif_codes.h",
        ] {
            assert_eq!(
                lint(
                    "engine/ps2/renderer/a.cpp",
                    &format!("#include <{header}>\n")
                ),
                ["gfx-sdk"],
                "{header}"
            );
        }
        assert_eq!(
            lint("samples/x/main.cpp", "#include <gs_psm.h>\n"),
            ["gfx-sdk"]
        );
        assert!(
            lint(
                "engine/ps2/gfx/a.cpp",
                "#include <ee_regs.h>\n#include <kernel.h>\n"
            )
            .is_empty()
        );
        assert!(
            lint(
                "engine/ps2/gfx/a.cpp",
                "#include \"ember/engine/ps2/gfx/gs/gif.hpp\"\n"
            )
            .is_empty()
        );
        assert!(
            lint(
                "engine/a.cpp",
                "#include <gs_gp.h> // ember-lint: allow(gfx-sdk)\n"
            )
            .is_empty()
        );
    }

    #[test]
    fn threading_headers_only_in_pc_sys() {
        assert_eq!(
            lint("engine/sys/thread.cpp", "#include <thread>\n"),
            ["banned-header"]
        );
        assert!(lint("engine/pc/sys/thread.cpp", "#include <thread>\n").is_empty());
        assert!(lint("engine/sys/thread.hpp", "#include <thread>\n").is_empty());
        assert_eq!(
            lint("engine/sys/thread_util.hpp", "#include <mutex>\n"),
            ["banned-header"]
        );
        for header in ["semaphore", "pthread.h", "chrono"] {
            let include = format!("#include <{header}>\n");
            assert_eq!(lint("engine/sys/a.cpp", &include), ["banned-header"]);
            assert!(lint("engine/pc/sys/thread.cpp", &include).is_empty());
        }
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
    fn raw_allocation() {
        let flagged = |source: &str| lint("engine/renderer/a.cpp", source);
        assert_eq!(flagged("auto* p = new Foo();\n"), ["raw-allocation"]);
        assert_eq!(flagged("int* a = new int[4];\n"), ["raw-allocation"]);
        assert_eq!(
            flagged("auto* p = new (std::nothrow) Foo;\n"),
            ["raw-allocation"]
        );
        assert_eq!(flagged("delete p;\n"), ["raw-allocation"]);
        assert_eq!(flagged("delete[] a;\n"), ["raw-allocation"]);
        assert_eq!(
            flagged("void* raw = ::operator new(16);\n"),
            ["raw-allocation"]
        );
        assert_eq!(flagged("void* b = malloc(16);\n"), ["raw-allocation"]);
        assert_eq!(flagged("free(b);\n"), ["raw-allocation"]);
        assert_eq!(flagged("std::free(b);\n"), ["raw-allocation"]);
        assert_eq!(flagged("::free(b);\n"), ["raw-allocation"]);
        assert_eq!(flagged("return calloc(1, 2);\n"), ["raw-allocation"]);
        assert_eq!(flagged("f(realloc(p, 8));\n"), ["raw-allocation"]);

        assert!(flagged("::new (static_cast<void*>(&object)) T();\n").is_empty());
        assert!(flagged("T* t = new (memory) T(args);\n").is_empty());
        assert!(flagged("Foo(const Foo&) = delete;\n").is_empty());
        assert!(flagged("Foo& operator=(const Foo&) =delete;\n").is_empty());
        assert!(flagged("mem::free(p); pool.free(h); pool->free(h);\n").is_empty());
        assert!(flagged("void free(Handle handle);\n").is_empty());
        assert!(flagged("Released free(void* pointer);\n").is_empty());
        assert!(flagged("int renewal = free_slots + newest;\n").is_empty());
        assert!(flagged("// delete this, new idea, free(p)\n").is_empty());
        assert!(flagged("const char* s = \"new delete free(x)\";\n").is_empty());
        assert!(flagged("delete p; // ember-lint: allow(raw-allocation)\n").is_empty());
        assert!(flagged("#include <new>\n").is_empty());
        assert!(flagged("#  include <new>\n").is_empty());
        assert_eq!(flagged("#define MAKE_FOO new Foo()\n"), ["raw-allocation"]);

        // The heap itself may.
        assert!(lint("engine/ps2/mem/heap.cpp", "void* p = malloc(8);\n").is_empty());
        assert!(lint("engine/mem/heap.cpp", "delete p;\n").is_empty());
    }

    #[test]
    fn initializer_lists_use_braces() {
        let lint_cpp = |source: &str| lint("engine/a.hpp", source);
        assert_eq!(
            lint_cpp(
                "Foo(u32 size)\n    : m_size(size)\n    , m_data{ nullptr }\n    , m_count(0)\n{\n}\n"
            ),
            ["paren-init", "paren-init"]
        );
        assert_eq!(
            lint_cpp("Foo()\n    : detail::Base<T, 4>()\n{\n}\n"),
            ["paren-init"]
        );
        assert_eq!(
            lint_cpp("Foo(Foo&& other) noexcept\n    : m_x(other.m_x)\n{\n}\n"),
            ["paren-init"]
        );
        assert_eq!(
            lint_cpp("Foo()\n    : Foo{ 0 }\n    , m_y(1)\n{\n}\n"),
            ["paren-init"]
        );

        assert!(lint_cpp("Foo(u32 size)\n    : m_size{ size }\n    , Base{}\n{\n}\n").is_empty());
        assert!(lint_cpp("return ready\n    ? first(a)\n    : second(b);\n").is_empty());
        assert!(lint_cpp("return ready ? first(a)\n    : second(b);\n").is_empty());
        assert!(lint_cpp("class A final\n    : public B\n{\n};\n").is_empty());
        assert!(lint_cpp("call(first(a)\n    , second(b));\n").is_empty());
        assert!(
            lint_cpp("Foo(T value)\n    : m_value(value) // ember-lint: allow(paren-init)\n{\n}\n")
                .is_empty()
        );
    }

    #[test]
    fn float_parsing() {
        let flagged = |source: &str| lint("engine/json/a.cpp", source);
        assert_eq!(flagged("f32 v = strtof(text, nullptr);\n"), ["float-conv"]);
        assert_eq!(
            flagged("auto v = std::strtof(text, &end);\n"),
            ["float-conv"]
        );
        assert_eq!(
            flagged("x = atof(s) + strtod (s, 0);\n"),
            ["float-conv", "float-conv"]
        );
        assert_eq!(flagged("return ::strtold(s, 0);\n"), ["float-conv"]);

        assert!(flagged("parse_f32(text, &value);\n").is_empty());
        assert!(flagged("reader.strtof(text);\n").is_empty());
        assert!(flagged("parser->atof(text);\n").is_empty());
        assert!(flagged("int strtof_count = 0;\n").is_empty());
        assert!(flagged("// strtof(text) would round through double\n").is_empty());
        assert!(flagged("f32 v = strtof(t, 0); // ember-lint: allow(float-conv)\n").is_empty());
    }

    #[test]
    fn clock_calls() {
        let flagged = |source: &str| lint("engine/game/a.cpp", source);
        assert_eq!(flagged("u64 t = GetTimerSystemTime();\n"), ["time-api"]);
        assert_eq!(
            flagged("u64 t = TimerUSec2BusClock(90, 0);\n"),
            ["time-api"]
        );
        assert_eq!(
            flagged("clock_gettime(CLOCK_MONOTONIC, &a); ::mach_absolute_time();\n"),
            ["time-api", "time-api"]
        );
        assert_eq!(flagged("#include <chrono>\n"), ["banned-header"]);
        assert_eq!(flagged("#include <ctime>\n"), ["banned-header"]);

        assert!(flagged("u64 t = time::now();\n").is_empty());
        assert!(flagged("u64 t = timer.GetTimerSystemTime();\n").is_empty());
        assert!(flagged("u32 GetTimerSystemTime_calls = 0;\n").is_empty());
        assert!(flagged("// GetTimerSystemTime() is ps2sdk's T2 clock\n").is_empty());
        assert!(lint("engine/ps2/time/time.cpp", "return GetTimerSystemTime();\n").is_empty());
        assert!(
            lint(
                "engine/pc/time/time.cpp",
                "clock_gettime(CLOCK_MONOTONIC, &now);\n"
            )
            .is_empty()
        );
    }

    #[test]
    fn thread_calls() {
        let flagged = |source: &str| lint("engine/ps2/renderer/a.cpp", source);
        assert_eq!(flagged("s32 id = CreateSema(&sema);\n"), ["thread-api"]);
        assert_eq!(
            flagged("WaitSema(id); iSignalSema(id);\n"),
            ["thread-api", "thread-api"]
        );
        assert_eq!(
            flagged("AddIntcHandler(INTC_VBLANK_S, &handler, -1);\n"),
            ["thread-api"]
        );
        assert_eq!(flagged("graph_wait_vsync();\n"), ["thread-api"]);
        assert_eq!(flagged("for (;;) SleepThread();\n"), ["thread-api"]);
        assert_eq!(flagged("DelayThread(1000);\n"), ["thread-api"]);

        assert!(flagged("semaphore.wait(); sys::sleep_us(1000);\n").is_empty());
        assert!(flagged("loader->StartThread(x);\n").is_empty());
        assert!(flagged("u32 WaitSema_count = 0;\n").is_empty());
        assert!(flagged("// graph_wait_vsync() spins\n").is_empty());
        assert!(flagged("graph_wait_vsync(); // ember-lint: allow(thread-api)\n").is_empty());
        assert!(lint("engine/ps2/sys/thread.cpp", "WaitSema(m_id);\n").is_empty());
        assert!(lint("engine/ps2/sys/interrupt.cpp", "EnableIntc(cause);\n").is_empty());
    }

    #[test]
    fn iop_calls() {
        let flagged = |source: &str| lint("engine/ps2/sys/fs/usb.cpp", source);
        assert_eq!(flagged("while (!SifIopReset(\"\", 0)) {}\n"), ["iop-api"]);
        assert_eq!(
            flagged("SifExecModuleBuffer(image, size, 0, nullptr, &result);\n"),
            ["iop-api"]
        );
        assert_eq!(
            flagged("sbv_patch_enable_lmb(); sbv_patch_fileio();\n"),
            ["iop-api", "iop-api"]
        );
        assert_eq!(flagged("fileXioSetRWBufferSize(65536);\n"), ["iop-api"]);
        assert_eq!(
            lint(
                "engine/game/run.cpp",
                "SifLoadStartModule(path, 0, 0, &r);\n"
            ),
            ["iop-api"]
        );

        assert!(flagged("iop::module_manager().require(ModuleId::Padman);\n").is_empty());
        assert!(flagged("fileXioInit();\n").is_empty());
        assert!(flagged("// SifIopReset() drops host:\n").is_empty());
        assert!(lint("engine/ps2/sys/iop/module_manager.cpp", "SifIopSync();\n").is_empty());
    }

    #[test]
    fn input_calls() {
        let flagged = |source: &str| lint("engine/game/run.cpp", source);
        assert_eq!(flagged("padInit(0);\n"), ["input-api"]);
        assert_eq!(
            flagged("if (padRead(port, 0, &data) == 0) {}\n"),
            ["input-api"]
        );
        assert_eq!(flagged("PS2KbdReadRaw(&raw);\n"), ["input-api"]);
        assert_eq!(lint("samples/x/main.cpp", "PS2KbdInit();\n"), ["input-api"]);

        assert!(flagged("pads.update(); padding(x); pad(y); keyboard.PS2KbdInit();\n").is_empty());
        assert!(flagged("u32 padRead = 1; int x = padState;\n").is_empty());
        assert!(flagged("input::padInfo(x);\n").is_empty());
        assert!(
            lint(
                "engine/ps2/sys/input/pads.cpp",
                "padInit(0); padPortOpen(0, 0, area); PS2KbdInit();\n"
            )
            .is_empty()
        );
    }

    #[test]
    fn fs_calls() {
        let flagged = |source: &str| lint("engine/renderer/capture.cpp", source);
        assert_eq!(flagged("FILE* f = fopen(path, \"rb\");\n"), ["fs-api"]);
        assert_eq!(flagged("DIR* d = opendir(\"host:\");\n"), ["fs-api"]);
        assert_eq!(flagged("mkdir(path, 0755);\n"), ["fs-api"]);
        assert_eq!(flagged("int fd = fileXioOpen(path, 1);\n"), ["fs-api"]);
        assert_eq!(flagged("fioDclose(fd);\n"), ["fs-api"]);
        assert_eq!(flagged("sceCdRead(lba, 1, dst, &mode);\n"), ["fs-api"]);
        assert_eq!(flagged("mcOpen(0, 0, \"/SAVE/a\", 1);\n"), ["fs-api"]);
        assert_eq!(
            flagged("if (mcGetInfo(0, 0, &t, &f, &x) == 0) {}\n"),
            ["fs-api"]
        );
        assert_eq!(flagged("std::remove(path);\n"), ["fs-api"]);
        assert_eq!(flagged("::rename(from, to);\n"), ["fs-api"]);
        assert_eq!(flagged("if (::open(path, 0) < 0) {}\n"), ["fs-api"]);
        assert_eq!(lint("samples/x/main.cpp", "fopen(p, \"w\");\n"), ["fs-api"]);

        assert!(flagged("fs::remove(\"user/x\");\n").is_empty());
        assert!(flagged("sys::fs::remove(\"user/x\");\n").is_empty());
        assert!(flagged("list.remove(item); remove(item); file.open(path);\n").is_empty());
        assert!(flagged("bool open(const char* path);\n").is_empty());
        assert!(flagged("mystd::remove(x);\n").is_empty());
        assert!(flagged("fileXioInit();\n").is_empty());
        assert!(
            lint(
                "engine/ps2/sys/iop/module_manager.cpp",
                "fileXioInit(); fileXioSetRWBufferSize(65536);\n"
            )
            .is_empty()
        );
        assert!(
            flagged("fiona(x); fileXiox(y); sceCdrom(z); mcount(w); card.mcOpen(v);\n").is_empty()
        );
        assert!(flagged("// fopen() is fs's\n").is_empty());
        assert!(
            lint(
                "engine/ps2/sys/fs/native.cpp",
                "fileXioOpen(p, 1); fioDopen(p); sceCdSync(1); mcSync(1, &c, &r);\n"
            )
            .is_empty()
        );
        assert!(
            lint(
                "engine/pc/sys/fs/native.cpp",
                "std::fopen(p, \"rb\"); std::remove(p);\n"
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
