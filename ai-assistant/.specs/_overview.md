---
predictable: overview
---
## Project overview

`ai-assistant` is made of 2 areas — contrib and tools — described area by area below. This run looked at `contrib/distro-packaging`, `contrib/homebrew/core`, `contrib/homebrew/tap/Formula` and `tools` only — `docs` (4 source files) and `tests` (2171) are in this repository and were not examined, so nothing below describes them. Written by the run of 2026-12-22T17:22:09+00:00[UTC].

`ai-assistant` — “Xwpe is a programming editor and IDE for UNIX terminals and X11,.” 2 modules. 0 carry an inferred requirement, 7 stated failures.

The analysis produced 24 obligations in all: 24 not known to be reached by any caller. The requirements and the observed behaviours are on the specification pages themselves, and Needs attention below lists one finding per class of defect, so a class with several findings gets one row and the rest are on the pages below.

`obligation` — one thing this run had to settle about one operation, most often that a particular failure cannot be reached. The 85 above are counted in these, and an obligation is not a finding: one the run could not settle reaches a page only when it can be stated as something a caller could act on.
`class of defect` — the family a row stands for, not one occurrence. A class can hold several distinct checks, so one row can stand for several findings. The module list further down gives each file's own counts.

### How these numbers reconcile

7 of the stated failures on those pages come from the deterministic inference rather than from this analysis, so they are counted in the module census at the top of this page and not in the obligation total above. The rest name a throw and the condition that reaches it, and no caller this analysis can see is known to meet that condition — so they are counted here and are on no page rather than stated as something a caller must do; they are in the findings in Predictable Code (the Control Center, or your editor).

0 of 2 modules produced an inferred requirement. The other 2 produced none — that is not evidence they are correct. Here, a module is a translated source file with at least one declaration; test files are not counted. This analysis looked at 35 functions: 6 carry an obligation it could not discharge, 29 came back clean,. 6 of those 6 do not reach a page: an obligation this analysis cannot state in a way a reader could act on is counted here and withheld there. 28 of the 29 had no recorded obligation, so nothing was established about those. Here `clean` means this analysis refuted nothing, never that nothing is wrong. No requirement was proved in this run: `verified` means the operation performs the check in its own code, read from that code, and nothing here was discharged as a theorem.

### `contrib`

Its modules are grouped in 1 part: `distro-packaging` (1).

0 of 1 modules carry an inferred requirement.

### `tools`

Modules: Gen-rowfind-fold

0 of 1 modules carry an inferred requirement, 7 stated failures.

- `gen-rowfind-fold.py` — Provides `is_scalar`, `utf8_length`, `read_mappings`, `fold_of` and 9 more. `build_fold`, `check_one_image` and `standin_range_from` can fail with the error `Refused`; `build_fold` and `main` can be rejected with the error "Refused" — it delegates to `check_one_image`, which enforces that precondition; `main` can be rejected with the error "Refused" — it delegates to `build_fold`, which enforces that precondition; `main` can be rejected with the error "Refused" — it delegates to `standin_range_from`, which enforces that precondition. 7 stated failures. `build_fold` has 4 failure conditions and 2 of them are stated on its page, `check_one_image` has 2 failure conditions and 1 of them is stated on its page and `standin_range_from` has 4 failure conditions and 1 of them is stated on its page — the rest are in the findings in Predictable Code (the Control Center, or your editor).

A requirement is a condition an operation needs in order not to fail in the way its own row names — an operation with several failures carries a row for each, and meeting one says nothing about the others. Some a caller supplies, others the operation establishes and checks itself. Nobody has checked the callers.


**stated failure** — the operation is stated to fail with a named error — a behaviour it has, and one this analysis did not settle as prevented.
