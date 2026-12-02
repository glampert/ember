// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lexer.rs
// Brief: C++ scanner that blanks out comments and literals for the lint rules.
// ================================================================================================

//! A tiny C++ scanner: blanks out comments and string/char literals (keeping line structure),
//! so the rules only see code. Good enough for lint rules; not a C++ parser.

/// Returns `source` with comments and literal contents replaced by spaces. Newlines are kept,
/// so line and column numbers stay valid. Line comments are returned separately per line, for
/// `ember-lint: allow(...)` suppressions.
pub struct Stripped {
    pub code: String,
    /// The text of the `//` comment on each line (empty if none), indexed by 0-based line.
    pub line_comments: Vec<String>,
}

pub fn strip(source: &str) -> Stripped {
    let chars: Vec<char> = source.chars().collect();
    let mut code = String::with_capacity(source.len());
    let mut line_comments = vec![String::new()];
    let mut i = 0;

    let blank = |c: char| if c == '\n' { '\n' } else { ' ' };

    while i < chars.len() {
        let c = chars[i];
        let next = chars.get(i + 1).copied();
        match (c, next) {
            ('/', Some('/')) => {
                let start = i;
                while i < chars.len() && chars[i] != '\n' {
                    i += 1;
                }
                let comment: String = chars[start..i].iter().collect();
                if let Some(last) = line_comments.last_mut() {
                    last.push_str(&comment);
                }
                code.extend(std::iter::repeat_n(' ', i - start));
            }
            ('/', Some('*')) => {
                code.push_str("  ");
                i += 2;
                while i < chars.len() && !(chars[i] == '*' && chars.get(i + 1) == Some(&'/')) {
                    if chars[i] == '\n' {
                        line_comments.push(String::new());
                    }
                    code.push(blank(chars[i]));
                    i += 1;
                }
                let closing = (chars.len() - i).min(2);
                code.extend(std::iter::repeat_n(' ', closing));
                i += closing;
            }
            ('R', Some('"')) if is_raw_string_start(&chars, i) => {
                // R"delim( ... )delim"
                let open = i + 2;
                let paren = chars[open..]
                    .iter()
                    .position(|&ch| ch == '(')
                    .map(|p| open + p);
                let Some(paren) = paren else {
                    code.push(c);
                    i += 1;
                    continue;
                };
                let delim: String = chars[open..paren].iter().collect();
                let terminator: Vec<char> = format!("){delim}\"").chars().collect();
                code.push_str("R\"");
                i = open;
                while i < chars.len() && !chars[i..].starts_with(&terminator) {
                    if chars[i] == '\n' {
                        line_comments.push(String::new());
                    }
                    code.push(blank(chars[i]));
                    i += 1;
                }
                let closing = (chars.len() - i).min(terminator.len());
                code.extend(std::iter::repeat_n(' ', closing.saturating_sub(1)));
                if closing > 0 {
                    code.push('"');
                }
                i += closing;
            }
            ('"', _) | ('\'', _) if !(c == '\'' && is_digit_separator(&chars, i)) => {
                let quote = c;
                code.push(quote);
                i += 1;
                while i < chars.len() && chars[i] != quote && chars[i] != '\n' {
                    if chars[i] == '\\' && i + 1 < chars.len() {
                        code.push(' ');
                        i += 1;
                    }
                    code.push(blank(chars[i]));
                    i += 1;
                }
                if i < chars.len() && chars[i] == quote {
                    code.push(quote);
                    i += 1;
                }
            }
            _ => {
                if c == '\n' {
                    line_comments.push(String::new());
                }
                code.push(c);
                i += 1;
            }
        }
    }
    Stripped {
        code,
        line_comments,
    }
}

fn is_raw_string_start(chars: &[char], i: usize) -> bool {
    // `R"` preceded by an identifier character is part of an identifier (e.g. `FOOR"`), and
    // prefixes like u8R / LR still start a raw string.
    match i.checked_sub(1).map(|p| chars[p]) {
        None => true,
        Some(prev) => {
            !(prev.is_alphanumeric() || prev == '_') || matches!(prev, '8' | 'L' | 'u' | 'U')
        }
    }
}

/// `1'000'000`: a quote between digits is a digit separator, not a char literal.
fn is_digit_separator(chars: &[char], i: usize) -> bool {
    let prev = i.checked_sub(1).map(|p| chars[p]);
    let next = chars.get(i + 1);
    prev.is_some_and(|p| p.is_ascii_hexdigit()) && next.is_some_and(|n| n.is_ascii_hexdigit())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn blanks_comments_and_strings_but_keeps_lines() {
        let source = "int a; // double\nconst char* s = \"double\"; /* double\n */ char c = 'd';\n";
        let stripped = strip(source);
        assert!(!stripped.code.contains("double"));
        assert_eq!(stripped.code.lines().count(), source.lines().count());
        assert_eq!(stripped.line_comments[0], "// double");
        assert!(stripped.code.contains("int a;"));
    }

    #[test]
    fn handles_raw_strings_and_digit_separators() {
        let stripped = strip("auto s = R\"x(double)x\"; int n = 1'000;");
        assert!(!stripped.code.contains("double"));
        assert!(stripped.code.contains("1'000"));
    }
}
