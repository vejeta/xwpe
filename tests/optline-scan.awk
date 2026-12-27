# optline-scan.awk -- who is given the stream of a settings file.
#
# Used by tests/check-optline.sh.  Reads one C source, strips its comments,
# and for every function names each place where the stream of a settings
# file (a variable called opt_file or fp) is given to something that is not
# on the list of what may have it:
#
#   - the owner's own functions (wpe_optline_*, e_opt_put_*, e_prj_put_*)
#     and the writers that only hand the stream on (-v helpers=...);
#   - fprintf, only with a format that is one literal whose conversions are
#     numbers, fputs only with a literal, fputc only with a character literal;
#   - closing and reading the stream (-v quiet=...);
#   - the functions named in -v allowed=..., the ones that copy lines a file
#     already had or print a constant of the editor.
#
# Everything else that names the stream is an offender, whatever it is called
# and however its format is spelled.  An assignment to the stream is held to
# the openers in -v openers=...
#
# Prints "file:line: text" for each offender.  -v file=NAME names the source,
# -v only=REGEX holds the scan to functions whose name matches.

function is_idc(c) { return c ~ /[A-Za-z0-9_]/ }

function word_at(s, p, w,   n, before, after) {
    n = length(w)
    if (substr(s, p, n) != w) return 0
    before = (p > 1) ? substr(s, p - 1, 1) : " "
    after = substr(s, p + n, 1)
    return !is_idc(before) && !is_idc(after)
}

# The identifier that ends just before position q (spaces skipped).
function name_before(s, q,   e, b) {
    e = q
    while (e > 0 && substr(s, e, 1) ~ /[ \t]/) e--
    b = e
    while (b > 0 && is_idc(substr(s, b, 1))) b--
    return substr(s, b + 1, e - b)
}

# The position of the "(" that opens the call around p, 0 when there is none
# before the start of the statement.
function enclosing_open(s, p, lo,   q, d, c) {
    d = 0
    for (q = p - 1; q >= lo; q--) {
        c = substr(s, q, 1)
        if (c == ")") d++
        else if (c == "(") { if (d == 0) return q; d-- }
        else if ((c == ";" || c == "{" || c == "}") && d == 0) return 0
    }
    return 0
}

# The position of the ")" that closes the "(" at q.
function close_of(s, q,   d, i, c, n) {
    d = 0
    n = length(s)
    for (i = q; i <= n; i++) {
        c = substr(s, i, 1)
        if (c == "(") d++
        else if (c == ")") { d--; if (d == 0) return i }
    }
    return n
}

# The i-th top-level argument of the call whose "(" is at q.
function arg_of(s, q, k,   e, i, c, d, cur, n, inq, ch) {
    e = close_of(s, q)
    d = 0; cur = ""; n = 1; inq = ""
    for (i = q + 1; i < e; i++) {
        c = substr(s, i, 1)
        if (inq != "") {
            cur = cur c
            if (c == "\\") { cur = cur substr(s, i + 1, 1); i++ }
            else if (c == inq) inq = ""
            continue
        }
        if (c == "\"" || c == "'") { inq = c; cur = cur c; continue }
        if (c == "(" ) d++
        if (c == ")") d--
        if (c == "," && d == 0) { if (n == k) return cur; n++; cur = ""; continue }
        cur = cur c
    }
    return (n == k) ? cur : ""
}

function trim(x) { gsub(/^[ \t]+|[ \t]+$/, "", x); return x }

# A format that is literals only, with conversions of numbers only.
function number_format(f,   t) {
    f = trim(f)
    if (f !~ /^"([^"\\]|\\.)*"([ \t]*"([^"\\]|\\.)*")*$/) return 0
    t = f
    gsub(/%%/, "", t)
    gsub(/%[-+ #0-9]*(l|ll|z)?[diuxX]/, "", t)
    return index(t, "%") == 0
}

function plain_literal(f) {
    f = trim(f)
    return f ~ /^"([^"\\]|\\.)*"([ \t]*"([^"\\]|\\.)*")*$/
}

function char_literal(f) {
    f = trim(f)
    return f ~ /^'([^'\\]|\\.[0-7a-z]*)'$/
}

function line_of(p) { return lineof[p] }

function offend(p, why) {
    printf "%s:%d: in %s: %s\n", file, line_of(p), curfn, why
    bad++
}

function in_list(name, list,   n, a, i) {
    n = split(list, a, " ")
    for (i = 1; i <= n; i++) if (a[i] == name) return 1
    return 0
}

function prefix_ok(name) {
    return name ~ /^(wpe_optline_|e_opt_put_|e_prj_put_)/
}

# Judge the stream named at p, inside the function fn.
function judge(p, fn,   q, name, a2, k, after, lead, line_start) {
    q = enclosing_open(code, p, fstart)
    if (q == 0) {
        # No call around it: a declaration or an assignment.
        lead = substr(code, (p > 12 ? p - 12 : 1), (p > 12 ? 12 : p - 1))
        if (lead ~ /FILE[ \t]*\*[ \t]*$/) return
        after = substr(code, p + length(cur_var))
        if (after ~ /^[ \t]*=[^=]/) {
            sub(/^[ \t]*=[ \t]*/, "", after)
            name = after
            sub(/[^A-Za-z0-9_].*/, "", name)
            if (in_list(name, openers)) return
            offend(p, "the stream is given by " name)
            return
        }
        offend(p, "the stream is named outside a call that may have it")
        return
    }
    name = name_before(code, q - 1)
    if (name == "if" || name == "while" || name == "for" || name == "sizeof") return
    if (prefix_ok(name) || in_list(name, helpers) || in_list(name, quiet)) return
    if (name == "fprintf") {
        if (!number_format(arg_of(code, q, 2))) offend(p, "fprintf with a format that is not numbers only")
        return
    }
    if (name == "fputs") {
        if (!plain_literal(arg_of(code, q, 1))) offend(p, "fputs of a text that is not a literal")
        return
    }
    if (name == "fputc" || name == "putc") {
        if (!char_literal(arg_of(code, q, 1))) offend(p, name " of a character that is not a literal")
        return
    }
    offend(p, "the stream is given to " name)
}

# Does this function write at all?  A function that only reads its stream
# (parses, closes) is no writer of a settings file; one that prints, or that
# hands a value to the owner, is, and every use of its stream is judged.
function writes(a, b,   body) {
    body = " " substr(code, a, b - a + 1)
    return body ~ /[^A-Za-z0-9_](fprintf|fputs|fputc|putc|fwrite|vfprintf|dprintf|vdprintf|write|pwrite|wpe_optline_[a-z_]*|e_opt_put_[a-z_]*|e_prj_put_[a-z_]*)[ \t]*\(/
}

# Writers that do not take the stream by name still reach a file by its
# descriptor: in a function that holds a stream they are offenders too.  (Only
# what follows the first mention of the stream is seen, which is where a
# function that writes has it.)
function banned_at(p,   i, n, a, w) {
    n = split("dprintf vdprintf vfprintf fwrite write pwrite writev", a, " ")
    for (i = 1; i <= n; i++) {
        w = a[i]
        if (word_at(code, p, w) && substr(code, p + length(w)) ~ /^[ \t]*\(/)
            offend(p, "a writer that goes round the stream: " w)
    }
}


# The scan is one pass over the source, a line at a time, and keeps only the
# text of the function it is in: the stripped text of a whole source is
# hundreds of kilobytes, and an awk whose substr() walks a string from its
# start (the one true awk with UTF-8 text does) would take the square of that
# for every character it looks at.  A function is a few thousand characters.

# Keep one character of the stripped text: in the head of the next function
# (what stands between the last ";" or "}" of the top level and its "{"), or
# in the text of the function being read.
function keep(c, ln) {
    if (depth == 0) { head = head c; return }
    if (track) { ftext = ftext c; lineof[++flen] = ln }
}

# The "{" at the top level opens a function when the text before it ends in
# a ")" whose "(" is preceded by the function's name.
function open_function(c, ln,   k, dd, ch) {
    k = length(head)
    while (k > 0 && substr(head, k, 1) ~ /[ \t]/) k--
    fname = ""
    if (substr(head, k, 1) == ")") {
        dd = 0
        for (; k > 0; k--) {
            ch = substr(head, k, 1)
            if (ch == ")") dd++
            else if (ch == "(") { dd--; if (dd == 0) break }
        }
        fname = name_before(head, k - 1)
    }
    head = ""
    track = (fname != "")
    if (track) { ftext = c; flen = 1; lineof[1] = ln }
}

# The "}" that closes a function at the top level: judge its text.
function close_function(   p, ch, q, d) {
    if (track) {
        code = ftext
        fstart = 1
        fend = flen
        if ((only == "" || fname ~ only) && !in_list(fname, allowed) && writes(fstart, fend)) {
            curfn = fname
            for (p = fstart; p <= fend; p++) {
                ch = substr(code, p, 1)
                if (ch == "\"" || ch == "'") {
                    q = ch
                    for (p++; p <= fend; p++) {
                        d = substr(code, p, 1)
                        if (d == "\\") { p++; continue }
                        if (d == q) break
                    }
                    continue
                }
                if (!is_idc(ch)) continue
                if (p > 1 && is_idc(substr(code, p - 1, 1))) continue
                if (word_at(code, p, "opt_file")) { cur_var = "opt_file"; seen = 1; judge(p, fname) }
                else if (word_at(code, p, "fp")) { cur_var = "fp"; seen = 1; judge(p, fname) }
                else if (seen) banned_at(p)
            }
            seen = 0
        }
    }
    track = 0
    fname = ""
    ftext = ""
    flen = 0
    head = ""
}

# One character of the stripped text: braces and parentheses count only
# outside a literal, and a literal ends at its own quote, a backslash taking
# the character after it.
function feed(c, ln) {
    if (q2 != "") {
        keep(c, ln)
        if (esc2) esc2 = 0
        else if (c == "\\") esc2 = 1
        else if (c == q2) q2 = ""
        return
    }
    if (c == "\"" || c == "'") { q2 = c; esc2 = 0; keep(c, ln); return }
    if (c == "{") {
        if (depth == 0) open_function(c, ln)
        else keep(c, ln)
        depth++
    } else if (c == "}") {
        if (depth > 0) keep(c, ln)
        depth--
        if (depth == 0) close_function()
    } else {
        keep(c, ln)
        if (c == ";" && depth == 0) head = ""
    }
}

{
    s = $0 "\n"
    L = length(s)
    for (i = 1; i <= L; i++) {
        c = substr(s, i, 1)
        if (incom) {
            if (c == "*" && substr(s, i + 1, 1) == "/") { incom = 0; i++ }
            continue
        }
        if (instr != "") {
            feed(c, NR)
            if (c == "\\") { feed(substr(s, i + 1, 1), NR); i++ }
            else if (c == instr) instr = ""
            continue
        }
        if (c == "/" && substr(s, i + 1, 1) == "*") { incom = 1; i++; continue }
        if (c == "/" && substr(s, i + 1, 1) == "/") break
        if (c == "\"" || c == "'") instr = c
        if (c == "\n") c = " "
        feed(c, NR)
    }
}

END { exit (bad > 0) }
