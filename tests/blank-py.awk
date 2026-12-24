# blank-py.awk -- the one blanker of Python comments and literals for the check
# scripts, beside tests/blank-c.awk.  Not run by itself: a script reads this
# file into a shell variable and puts it in front of its own awk program,
#
#     BLANK_PY=$(cat "$(dirname "$0")/blank-py.awk")
#     awk "$BLANK_PY"'  { line = blank_py($0) ... }' FILE...
#
# so the same text runs under gawk, mawk, busybox awk and the one-true-awk of
# the BSDs (one program text, no second -f file).
#
# blank_py(s) - the line with its comment cut off and the contents of its
# string literals (single, double and triple quoted) blanked, the quotes kept;
# the output has the same length as the input up to the comment.  The state
# that crosses lines (inside a triple-quoted string) is `tq`, the quote that
# opened it, "" outside one; the caller sets it to "" at the start of each
# file.
function blank_py(s,   out, i, n, c, d, q) {
  out = ""; n = length(s); i = 1
  while (i <= n) {
    c = substr(s, i, 1); d = substr(s, i, 3)
    if (tq != "") {
      if (d == tq) { tq = ""; i += 3; out = out "   " } else { i++; out = out " " }
      continue
    }
    if (d == "\"\"\"" || d == "\047\047\047") { tq = d; i += 3; out = out "   "; continue }
    if (c == "#") break
    if (c == "\"" || c == "\047") {
      q = c; out = out q; i++
      while (i <= n && substr(s, i, 1) != q) {
        if (substr(s, i, 1) == "\\") { i++; out = out " " }
        i++; out = out " "
      }
      out = out q; i++
      continue
    }
    out = out c; i++
  }
  return out
}
