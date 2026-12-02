# Structured, name-based checks around the calls that end a window.
# Input has already been through blank-c.awk.  This is deliberately not an
# alias analysis: a callee that ends a window it was not handed by name, and
# a second name for the same window, remain sanitizer questions.

function isname(t) { return t ~ /^[A-Za-z_][A-Za-z0-9_]*$/ }
function direct_closer(t) {
 return t == "e_window_close" || t == "e_window_discard" ||
        t == "e_window_close_top"
}
function closer(t) {
 return direct_closer(t) || t == "e_recover_into_clipboard" ||
        t == "WpeSaveAsTranscript" || t == "e_edit_drop_window" ||
        t == "e_edit_refuse_file"
}
function make_node(kind, first, last, parent) {
 nn++
 nk[nn] = kind; ns[nn] = first; ne[nn] = last; np[nn] = parent
 nr[nn] = parsing_root
 return nn
}
function matching(open,   i, left, right, depth) {
 left = tok[open]
 right = left == "(" ? ")" : left == "{" ? "}" : "]"
 depth = 0
 for (i = open; i <= nt; i++) {
  if (tok[i] == left) depth++
  else if (tok[i] == right) {
   depth--
   if (depth == 0) return i
  }
 }
 return 0
}
function simple_stmt(at, limit, parent,   i, n, k, word) {
 word = tok[at]
 if ((word == "case" || word == "default") && at <= limit) {
  i = at
  while (i <= limit && tok[i] != ":" && tok[i] != "}") i++
  n = make_node("simple", at, i, parent)
 } else if (isname(word) && tok[at + 1] == ":" && word != "default") {
  n = make_node("simple", at, at + 1, parent)
  labels[parsing_root, word] = n
 } else {
  i = at
  while (i <= limit && tok[i] != ";" && tok[i] != "}") {
   if ((tok[i] == "(" || tok[i] == "{" || tok[i] == "[") && mate[i]) {
    i = mate[i] + 1
    continue
   }
   i++
  }
  n = make_node("simple", at, i, parent)
 }
 for (k = ns[n]; k <= ne[n]; k++) statement[k] = n
 return n
}
function parse_stmt(at, limit, parent,   n, p, q, r, body, other, word, k) {
 if (at > limit) return 0
 word = tok[at]
 if (word == "{") {
  q = mate[at]
  if (!q || q > limit + 1) return simple_stmt(at, limit, parent)
  n = make_node("block", at, q, parent)
  parse_block(at + 1, q - 1, n)
  return n
 }
 if (word == "if" || word == "while" || word == "for" || word == "switch") {
  p = at + 1
  if (tok[p] != "(" || !mate[p]) return simple_stmt(at, limit, parent)
  q = mate[p]
  n = make_node(word == "if" ? "if" : word == "switch" ? "switch" : "loop",
                at, q, parent)
  if (word == "if") for (k = at; k <= q; k++) condition[k] = n
  body = parse_stmt(q + 1, limit, n)
  nb[n] = body
  r = body ? ne[body] + 1 : q + 1
  if (word == "if" && tok[r] == "else") {
   other = parse_stmt(r + 1, limit, n)
   no[n] = other
   if (other) ne[n] = ne[other]
  } else if (body) ne[n] = ne[body]
  return n
 }
 if (word == "do") {
  n = make_node("loop", at, at, parent)
  body = parse_stmt(at + 1, limit, n)
  nb[n] = body
  if (body) {
   ne[n] = ne[body]
   if (tok[ne[n] + 1] == "while") {
    p = ne[n] + 2
    if (tok[p] == "(" && mate[p]) ne[n] = mate[p] + 1
   }
  }
  return n
 }
 return simple_stmt(at, limit, parent)
}
function parse_block(first, limit, parent,   at, n, previous) {
 at = first
 previous = 0
 while (at <= limit) {
  n = parse_stmt(at, limit, parent)
  if (!n) break
  if (!nf[parent]) nf[parent] = n
  if (previous) nx[previous] = n
  previous = n
  if (ne[n] < at) break
  at = ne[n] + 1
 }
}
function following(n,   p) {
 if (!n) return 0
 if (nx[n]) return nx[n]
 p = np[n]
 if (!p) return 0
 if (nk[p] == "loop" && nb[p] == n) return nb[p]
 return following(p)
}
function enclosing(n, kind,   p) {
 p = np[n]
 while (p) {
  if (nk[p] == kind || (kind == "break" && nk[p] == "switch")) return p
  p = np[p]
 }
 return 0
}
function member_name(i) {
 return tok[i - 1] == "." || tok[i - 1] == "->"
}
function whole_assignment(n, var,   i) {
 for (i = ns[n]; i <= ne[n]; i++) if (tok[i] == var && !member_name(i)) {
  if (tok[i + 1] == "=") return 1
  return 0
 }
 return 0
}
function allowed_open_question(i, var) {
 if (tok[i - 2] == "e_window_is_open" && tok[i - 1] == "(" &&
     tok[i + 1] == ",") return 1
 if (tok[i - 3] == "e_window_is_open" && tok[i - 2] == "(" &&
     tok[i - 1] == "," && tok[i + 1] == ")") return 1
 return 0
}
function use_after(n, var,   i) {
 for (i = ns[n]; i <= ne[n]; i++) {
  if (tok[i] != var || member_name(i)) continue
  if (tok[i + 1] == "=") return
  if (allowed_open_question(i, var)) continue
  print file ":" source_line[i] ": use after close at " current_close " of " var
  return
 }
}
function visit(n, var,   key, p, first) {
 if (!n) return
 key = n SUBSEP var
 if (seen[key]) return
 seen[key] = 1
 if (nk[n] == "simple") {
  use_after(n, var)
  if (whole_assignment(n, var)) return
  if (tok[ns[n]] == "return") return
  if (tok[ns[n]] == "break") {
   p = enclosing(n, "break")
   if (p) visit(following(p), var)
   return
  }
  if (tok[ns[n]] == "continue") {
   p = enclosing(n, "loop")
   if (p) visit(nb[p], var)
   return
  }
  if (tok[ns[n]] == "goto") {
   p = labels[nr[n], tok[ns[n] + 1]]
   if (p) visit(p, var)
   return
  }
  visit(following(n), var)
  return
 }
 if (nk[n] == "if") {
  if (nb[n]) visit(nb[n], var)
  if (no[n]) visit(no[n], var)
  else visit(following(n), var)
  return
 }
 if (nk[n] == "loop") {
  if (nb[n]) visit(nb[n], var)
  visit(following(n), var)
  return
 }
 first = nf[n]
 if (first) visit(first, var)
 else visit(following(n), var)
}
function argument(call, wanted,   i, end, depth, which, start, finish) {
 end = mate[call + 1]
 depth = 0; which = 0; start = call + 2
 for (i = call + 1; i <= end; i++) {
  if (tok[i] == "(") { depth++; continue }
  if (tok[i] == ")") {
   depth--
   if (depth == 0) {
    which++
    if (which == wanted) { finish = i - 1; break }
   }
   continue
  }
  if (tok[i] == "," && depth == 1) {
   which++
   if (which == wanted) { finish = i - 1; break }
   start = i + 1
  }
 }
 if (which != wanted || finish != start || !isname(tok[start])) return ""
 return tok[start]
}
function analyze_closers(   i, n, var, wanted) {
 for (i = 1; i <= nt; i++) if (closer(tok[i]) && tok[i + 1] == "(" && function_at[i]) {
  wanted = tok[i] == "e_edit_drop_window" ? 2 : 1
  var = argument(i, wanted)
  if (var == "") {
   print file ":" source_line[i] ": closer argument must be a plain name"
   continue
  }
  delete seen
  current_close = source_line[i]
  if (condition[i]) visit(following(condition[i]), var)
  else {
   n = statement[i]
   if (n && tok[ns[n]] != "return") visit(following(n), var)
  }
 }
}
function function_name(root) { return root_name[root] }
function analyze_walks(   i, j, r, name, before, after) {
 for (i = 1; i <= nt - 3; i++) {
  if (tok[i] != "->" || tok[i + 1] != "f" || tok[i + 2] != "[") continue
  r = function_at[i]
  if (!r || !mate[i + 2]) continue
  before = tok[i - 1] == "==" || tok[i - 1] == "!="
  j = mate[i + 2]
  after = tok[j + 1] == "==" || tok[j + 1] == "!="
  if (!before && !after) continue
  name = function_name(r)
  if (!walk_reported[r]) {
   print file ":" name
   walk_reported[r] = 1
  }
 }
}
function analyze_declarations(   i, j, k, name, scope, closep, paren, braces) {
 for (i = 1; i <= nt; i++) {
  if (function_at[i]) { paren = 0; i = ne[function_at[i]]; continue }
  if (tok[i] == ";" && paren < 0) paren = 0
  if (tok[i] == "(") { paren++; continue }
  if (tok[i] == ")") { paren--; continue }
  if (parameter_decl[i]) continue
  if (tok[i] == "{") {
   closep = mate[i]
   if (!closep) continue
   name = ""
   if (tok[i - 1] == "struct" || tok[i - 2] == "struct") {
    name = tok[closep + 1]
    if (!isname(name) || name == ";") name = tok[i - 1]
   }
   braces++
   brace_close[braces] = closep
   brace_name[braces] = name
   continue
  }
  if (tok[i] == "}") {
   if (braces && brace_close[braces] == i) braces--
   continue
  }
  scope = braces ? brace_name[braces] : ""
  if ((tok[i] != "FENSTER" && !(tok[i] == "FNST" && tok[i - 1] == "struct")) ||
      tok[i + 1] != "*" || paren) continue
  j = i + 1
  while (tok[j] == "*" && isname(tok[j + 1])) {
   name = tok[j + 1]
   if (tok[j + 2] != "(") {
    if (scope != "" && scope != ";") print file ":" scope "." name
    else print file ":" name
   }
   while (j <= nt && tok[j] != "," && tok[j] != ";") j++
   if (tok[j] == ",") j++
  }
 }
}
function analyze_calls(   i, r) {
 for (i = 1; i <= nt; i++) {
  if (tok[i] != callee || tok[i + 1] != "(") continue
  r = function_at[i]
  if (r) print file ":" function_name(r)
 }
}
function analyze_candidates(   r, i, j, openp, closep, name, var, wanted) {
 for (r = 1; r <= roots; r++) {
  closep = ns[root[r]] - 1
  openp = root_open[root[r]]
  for (j = openp + 1; j < closep; j++) if (tok[j] == "FENSTER") {
   has_param[root[r]] = 1
   while (j < closep && tok[j] != "," && tok[j] != ";") {
    if (tok[j] == "*" && isname(tok[j + 1])) parameter[root[r], tok[j + 1]] = 1
    j++
   }
  }
 }
 for (i = 1; i <= nt; i++) if (closer(tok[i]) && tok[i + 1] == "(" && function_at[i]) {
  r = function_at[i]
  name = function_name(r)
  if (tok[i] == "e_window_close_top") {
   if (has_param[r] && !reported[r]) { print file ":" name; reported[r] = 1 }
   continue
  }
  for (wanted = 1; wanted <= 8; wanted++) {
   var = argument(i, wanted)
   if (var == "") break
   if (parameter[r, var] && !reported[r]) { print file ":" name; reported[r] = 1 }
  }
 }
}
BEGIN { nt = 0; nn = 0; roots = 0 }
{
 if (FNR == 1) {
  blank_incom = 0
  file = FILENAME
  sub(/^.*\//, "", file)
 }
 line = blank_c($0, 0)
 if (line ~ /^[ \t]*#/) next
 for (i = 1; i <= length(line); i++) {
  c = substr(line, i, 1)
  if (c ~ /[A-Za-z0-9_]/) {
   s = c
   while (i < length(line) && substr(line, i + 1, 1) ~ /[A-Za-z0-9_]/) {
    i++; s = s substr(line, i, 1)
   }
   tok[++nt] = s; source_line[nt] = FNR
  } else if (c !~ /[ \t\r]/) {
   d = substr(line, i + 1, 1)
   if ((c == "-" && d == ">") || (c == "=" && d == "=") ||
       (c == "!" && d == "=") || (c == "<" && d == "=") ||
       (c == ">" && d == "=") || (c == "&" && d == "&") ||
       (c == "|" && d == "|") || (c == "+" && d == "+") ||
       (c == "-" && d == "-")) { s = c d; i++ }
   else s = c
   tok[++nt] = s; source_line[nt] = FNR
  }
 }
}
END {
 for (i = 1; i <= nt; i++) if (tok[i] == "(" || tok[i] == "{" || tok[i] == "[") {
  mate[i] = matching(i)
  if (mate[i]) mate[mate[i]] = i
 }
 i = 1
 while (i <= nt) {
  if (tok[i] == "{" && mate[i]) {
   header = i - 1
   if (tok[header] == ";") {
    for (k = header; k > 0; k--) {
     if (tok[k] == ")") { header = k; break }
     if (tok[k] == "{" || tok[k] == "}") break
    }
   }
   if (tok[header] == ")" && mate[header]) {
    name = tok[mate[header] - 1]
    if (name != "if" && name != "for" && name != "while" && name != "switch") {
     roots++
     parsing_root = make_node("block", i, mate[i], 0)
     root[roots] = parsing_root
     root_name[parsing_root] = name
     root_open[parsing_root] = mate[header]
     for (j = header + 1; j < i; j++) parameter_decl[j] = 1
     for (j = i; j <= mate[i]; j++) function_at[j] = parsing_root
     parse_block(i + 1, mate[i] - 1, parsing_root)
    }
    i = mate[i] + 1
   } else i++
  } else i++
 }
 if (mode == "candidates") analyze_candidates()
 else if (mode == "calls") analyze_calls()
 else if (mode == "declarations") analyze_declarations()
 else if (mode == "walks") analyze_walks()
 else analyze_closers()
}
