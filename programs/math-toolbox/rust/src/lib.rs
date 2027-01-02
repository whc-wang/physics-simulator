// 安全 Rust LaTeX 预处理: 把用户输入的 LaTeX 规约为可解析的 ASCII 形式。
// 全程使用切片与 Option 边界检查, 无 unsafe、无裸指针、无越界下标。
#[cxx::bridge]
mod ffi {
    extern "Rust" {
        fn preprocess_latex_rs(input: &str) -> String;
    }
}

fn is_ident_char(b: u8) -> bool { b.is_ascii_alphanumeric() || b == b'_' }

// 所有切片均通过 get() 校验 UTF-8 字符边界, 非法边界返回空串而非 panic
fn sub(s: &str, a: usize, b: usize) -> String {
    s.get(a..b.min(s.len())).unwrap_or("").to_string()
}
fn from(s: &str, a: usize) -> String { sub(s, a, s.len()) }
fn rep(s: &mut String, a: &str, b: &str) { *s = s.replace(a, b); }

fn match_brace(s: &str, pos: usize) -> Option<usize> {
    let b = s.as_bytes();
    if b.get(pos) != Some(&b'{') { return None; }
    let mut d = 0usize;
    for (i, &c) in b.iter().enumerate().skip(pos) {
        if c == b'{' { d += 1; }
        else if c == b'}' {
            d = d.checked_sub(1)?;
            if d == 0 { return Some(i); }
        }
    }
    None
}

fn braces(s: &str, pos: usize) -> Option<(usize, String)> {
    let b = s.as_bytes();
    if b.get(pos) != Some(&b'{') { return None; }
    let mut d = 0usize;
    for (i, &c) in b.iter().enumerate().skip(pos) {
        if c == b'{' { d += 1; }
        else if c == b'}' {
            d = d.checked_sub(1)?;
            if d == 0 { return Some((i + 1, sub(s, pos + 1, i))); }
        }
    }
    None
}

fn parse_bound(s: &str, pos: usize) -> Option<(usize, String)> {
    let b = s.as_bytes();
    let c = *b.get(pos)?;
    if c == b'{' { return braces(s, pos); }
    if c.is_ascii_digit() {
        let mut j = pos;
        while let Some(&ch) = b.get(j) {
            if ch.is_ascii_digit() || ch == b'.' { j += 1; } else { break; }
        }
        return Some((j, sub(s, pos, j)));
    }
    // 单字节 ASCII 界限 (如果落在多字节 UTF-8 中间, get() 返回 None)
    let end = pos + 1;
    s.get(pos..end)?;
    Some((end, sub(s, pos, end)))
}

fn skip_space(s: &str, mut pos: usize) -> usize {
    let b = s.as_bytes();
    while let Some(&c) = b.get(pos) {
        if c.is_ascii_whitespace() { pos += 1; } else { break; }
    }
    pos
}

pub fn preprocess_latex_rs(input: &str) -> String {
    let mut s = input.to_string();
    // 键盘输入的数学符号归一化为 ASCII 记号
    for (a, b) in [
        ("\u{221A}", "sqrt"), ("\u{03C0}", "pi"), ("\u{03B8}", "theta"),
        ("\u{03B1}", "alpha"), ("\u{03B2}", "beta"), ("\u{03C4}", "tau"),
        ("\u{221E}", "inf"), ("\u{2264}", "<="), ("\u{2265}", ">="),
        ("\u{2260}", "!="), ("\u{2192}", "->"), ("\u{00B7}", "*"),
        ("\u{22C5}", "*"), ("\u{2212}", "-"), ("\u{00B2}", "^2"),
        ("\u{00B3}", "^3"), ("\u{00D7}", "*"), ("\u{00F7}", "/"),
    ] { rep(&mut s, a, b); }

    // #行列 矩阵创建: #33 -> matrix(3,3) (逐字符构造, 天然 UTF-8 安全)
    let mut out = String::with_capacity(s.len());
    let sb = s.as_bytes();
    let mut i = 0;
    while i < sb.len() {
        if sb[i] == b'#' && i + 2 < sb.len() && sb[i + 1].is_ascii_digit() && sb[i + 2].is_ascii_digit() {
            out.push_str(&format!("matrix({},{})", sb[i + 1] as char, sb[i + 2] as char));
            i += 3;
        } else if let Some(ch) = s[i..].chars().next() {
            out.push(ch);
            i += ch.len_utf8();
        } else { break; }
    }
    s = out;

    // 保留语义的命令必须先于通用删除
    for (a, b) in [
        ("\\left\\{", "{"), ("\\right\\}", "}"),
        ("\\left(", "("), ("\\right)", ")"),
        ("\\left[", "["), ("\\right]", "]"),
        ("\\{", "{"), ("\\}", "}"),
        ("\\text{ with }", " with "), ("\\text{ and }", " and "), ("\\text{ or }", " or "),
    ] { rep(&mut s, a, b); }

    for cmd in ["\\left", "\\right", "\\bigl", "\\bigr", "\\Bigl", "\\Bigr",
                "\\quad", "\\qquad", "\\,", "\\;", "\\:", "\\!", "\\ ", "\\displaystyle",
                "\\text{", "\\mathrm{"] {
        rep(&mut s, cmd, "");
    }
    rep(&mut s, "dfrac", "frac"); rep(&mut s, "tfrac", "frac");
    for (a, b) in [
        ("\\cdot", "*"), ("\\times", "*"), ("\\ast", "*"),
        ("\\leq", "<="), ("\\le", "<="), ("\\geq", ">="), ("\\ge", ">="),
        ("\\neq", "!="), ("\\ne", "!="), ("\\rightarrow", "->"),
        ("\\to", "->"), ("\\Rightarrow", "->"), ("\\approx", "="),
        ("\\pi", "pi"), ("\\tau", "tau"), ("\\infty", "inf"),
        ("\\theta", "theta"), ("\\alpha", "alpha"), ("\\beta", "beta"),
        ("\\Delta", "Delta"), ("\\lambda", "lambda"), ("\\sigma", "sigma"),
        ("\\sum", "sum"), ("\\prod", "prod"), ("\\int", "int"),
        ("\\ln", "ln"), ("\\log", "log"), ("\\sin", "sin"), ("\\cos", "cos"),
        ("\\tan", "tan"), ("\\exp", "exp"), ("\\abs", "abs"),
        ("\\begin{bmatrix}", "B[["), ("\\end{bmatrix}", "]]"),
        ("\\begin{pmatrix}", "B[["), ("\\end{pmatrix}", "]]"),
        ("\\begin{cases}", "cases["), ("\\end{cases}", "]"),
        ("\\begin{matrix}", "B[["), ("\\end{matrix}", "]]"),
        ("&", ","), ("\\\\", ";"),
    ] { rep(&mut s, a, b); }

    // \text{...} -> 内容
    for _ in 0..8 {
        let Some(p) = s.find("\\text{") else { break };
        let Some(q) = s[p + 6..].find('}').map(|k| p + 6 + k) else { break };
        s = format!("{}{}{}", sub(&s, 0, p), sub(&s, p + 6, q), from(&s, q + 1));
    }

    // \frac{a}{b} -> ((a)/(b))
    for _ in 0..16 {
        let Some(p) = s.find("\\frac") else { break };
        let q = skip_space(&s, p + 5);
        if s.as_bytes().get(q) != Some(&b'{') {
            s.replace_range(p..p + 5, "     ");
            continue;
        }
        let Some(e1) = match_brace(&s, q) else { break };
        let r = skip_space(&s, e1 + 1);
        if s.as_bytes().get(r) != Some(&b'{') {
            s.replace_range(p..p + 4, "    ");
            continue;
        }
        let Some(e2) = match_brace(&s, r) else { break };
        let num = sub(&s, q + 1, e1);
        let den = sub(&s, r + 1, e2);
        s = format!("{}(({})/({})){}", sub(&s, 0, p), num, den, from(&s, e2 + 1));
        let _ = r;
    }

    // \sqrt[n]{x} -> root(n,x), \sqrt{x} -> sqrt(x)
    for _ in 0..16 {
        let Some(p) = s.find("\\sqrt") else { break };
        let q = skip_space(&s, p + 5);
        let bytes = s.as_bytes();
        match bytes.get(q) {
            Some(b'[') => {
                let Some(rb) = s[q..].find(']').map(|k| q + k) else { break };
                let Some(e) = match_brace(&s, rb + 1) else { break };
                let n = sub(&s, q + 1, rb);
                let x = sub(&s, rb + 2, e);
                s = format!("{}root({},{}){}", sub(&s, 0, p), n, x, from(&s, e + 1));
            }
            Some(b'{') => {
                let Some(e) = match_brace(&s, q) else { break };
                let x = sub(&s, q + 1, e);
                s = format!("{}sqrt({}){}", sub(&s, 0, p), x, from(&s, e + 1));
            }
            Some(_) => s.replace_range(p..p + 5, "     "),
            None => break,
        }
    }

    // int_{a}^{b} body d(var) -> int[a,b,var]{body}
    for _ in 0..12 {
        let Some(p) = s.find("int_") else { break };
        if p > 0 && is_ident_char(s.as_bytes()[p - 1]) {
            s.replace_range(p..p + 4, "    ");
            continue;
        }
        let Some((q, lo)) = parse_bound(&s, p + 4) else { continue };
        if s.as_bytes().get(q) != Some(&b'^') {
            s.replace_range(p..p + 4, "    ");
            continue;
        }
        let Some((r, hi)) = parse_bound(&s, q + 1) else { break };
        let mut depth = 0i32;
        let mut bvar = "x".to_string();
        let mut dpos = None;
        let sb = s.as_bytes();
        for j in r..sb.len() {
            let c = sb[j];
            if c == b'{' || c == b'(' || c == b'[' { depth += 1; }
            else if c == b'}' || c == b')' || c == b']' {
                if depth == 0 { break; }
                depth -= 1;
            } else if depth == 0 && c == b'd'
                && sb.get(j + 1).is_some_and(|x| x.is_ascii_alphabetic())
                && !sb.get(j + 2).is_some_and(|x| is_ident_char(*x))
            {
                dpos = Some(j);
                bvar = (sb[j + 1] as char).to_string();
                break;
            }
        }
        let body = match dpos {
            Some(dp) => sub(&s, r, dp),
            None => from(&s, r),
        };
        s = match dpos {
            Some(dp) => {
                let tail = skip_space(&s, dp + 2);
                format!("{}int[{},{},{}]{{{}}}{}", sub(&s, 0, p), lo, hi, bvar, body, from(&s, tail))
            }
            None => format!("{}int[{},{},{}]{{{}}}", sub(&s, 0, p), lo, hi, bvar, body),
        };
    }

    // sum_{i=a}^{b} body -> sum[i,a,b]{body
    for _ in 0..12 {
        let Some(p) = s.find("sum_{") else { break };
        if p > 0 && is_ident_char(s.as_bytes()[p - 1]) {
            s.replace_range(p..p + 5, "     ");
            continue;
        }
        let Some((q, idx_spec)) = braces(&s, p + 4) else {
            s.replace_range(p..p + 5, "     ");
            continue;
        };
        if !s.as_bytes().get(q..q + 2).is_some_and(|x| x == b"^{") {
            s.replace_range(p..p + 5, "     ");
            continue;
        }
        let Some((r, hi)) = braces(&s, q + 1) else { break };
        let (var, lo) = match idx_spec.find('=') {
            Some(eq) => (sub(&idx_spec, 0, eq), from(&idx_spec, eq + 1)),
            None => ("k".to_string(), "1".to_string()),
        };
        let mut depth = 0i32;
        let mut closed = false;
        let sb = s.as_bytes();
        for j in r..sb.len() {
            let c = sb[j];
            if c == b'{' || c == b'(' || c == b'[' { depth += 1; }
            else if c == b'}' || c == b')' || c == b']' {
                if depth == 0 {
                    s.insert(j, '}');
                    closed = true;
                    break;
                }
                depth -= 1;
            } else if depth == 0 && matches!(c, b'+' | b'-' | b',' | b'=' | b'<' | b'>') {
                s.insert(j, '}');
                closed = true;
                break;
            }
        }
        if !closed { s.push('}'); }
        s = format!("{}sum[{},{},{}]{{{}", sub(&s, 0, p), var, lo, hi, from(&s, r));
    }

    // log_{b}(x) / log_b(x) -> logbase(b,x)
    for _ in 0..8 {
        let Some(p) = s.find("log_") else { break };
        if p > 0 && (s.as_bytes()[p - 1].is_ascii_alphanumeric() || s.as_bytes()[p - 1] == b'_') { break; }
        let mut q = p + 4;
        let bytes = s.as_bytes();
        let base = if bytes.get(q) == Some(&b'{') {
            let Some(r) = s[q..].find('}').map(|k| q + k) else { break };
            let b = sub(&s, q + 1, r);
            q = r + 1;
            b
        } else if let Some(&c) = bytes.get(q) {
            q += 1;
            (c as char).to_string()
        } else { break; };
        q = skip_space(&s, q);
        if s.as_bytes().get(q) == Some(&b'(') {
            let mut d = 0i32;
            let mut r = None;
            for j in q..s.as_bytes().len() {
                match s.as_bytes()[j] {
                    b'(' => d += 1,
                    b')' => { d -= 1; if d == 0 { r = Some(j); break; } }
                    _ => {}
                }
            }
            if let Some(r) = r {
                let arg = sub(&s, q + 1, r);
                s = format!("{}logbase({},{}){}", sub(&s, 0, p), base, arg, from(&s, r + 1));
                continue;
            }
        }
        break;
    }
    s
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn basics() {
        assert_eq!(preprocess_latex_rs("y=\\frac{1}{2}x^2"), "y=((1)/(2))x^2");
        assert_eq!(preprocess_latex_rs("\\sqrt{x+1}"), "sqrt(x+1)");
        assert_eq!(preprocess_latex_rs("\\sqrt[3]{x}"), "root(3,x)");
        assert_eq!(preprocess_latex_rs("\\int_{0}^{1} x^2 dx"), "int[0,1,x]{ x^2 }");
        assert_eq!(preprocess_latex_rs("#33"), "matrix(3,3)");
        assert_eq!(preprocess_latex_rs("\\text{ with }x=2"), " with x=2");
        assert_eq!(preprocess_latex_rs("\\log_{2}(8)"), "logbase(2,8)");
    }
    #[test]
    fn malformed_never_panics() {
        for bad in ["\\frac{1}{", "\\sqrt[3", "\\text{", "int_", "sum_{", "log_", "(((((", "\u{00B7}\\neq", "#", ""] {
            let _ = preprocess_latex_rs(bad);
        }
    }
}
