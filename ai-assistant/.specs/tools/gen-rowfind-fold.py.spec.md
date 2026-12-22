---
predictable: spec
---
## Specification Details
- **ID:** SPEC-001
- **Name:** tools/gen-rowfind-fold.py

### Description
`gen-rowfind-fold.py` — Gen-rowfind-fold. `build_fold` has 4 failure conditions and 2 of them are stated here, `check_one_image` has 2 failure conditions and 1 of them is stated here and `standin_range_from` has 4 failure conditions and 1 of them is stated here — the rest are in the findings in Predictable Code (the Control Center, or your editor). Can fail: “`build_fold` can fail with the error `Refused`.” 7 stated failures.

### Declarations

`gen-rowfind-fold` — Declares 13 functions:
- `is_scalar`(`cp`) — no requirement inferred
- `utf8_length`(`cp`) — no requirement inferred
- `read_mappings`(`path`) — no requirement inferred
- `fold_of`(`cp`, `upper`, `lower`) — no requirement inferred
- `case_classes`(`upper`, `lower`) — no requirement inferred
- `build_fold`(`upper`, `lower`, `standin_range`) — can fail with the error `Refused`; can be rejected with the error "Refused" — it delegates to `check_one_image`, which enforces that precondition — one of 4 conditions under which `build_fold` fails, and 2 of them are stated here
- `check_one_image`(`members`, `upper`, `lower`), `standin_range_from`(`header_path`) — can fail with the error `Refused`
- `fnv1a64`(`pairs`) — no requirement inferred
- `unicode_version_from`(`data_path`) — no requirement inferred
- `sha256_of`(`path`) — no requirement inferred
- `render`(`pairs`, `version`, `sha`) — no requirement inferred
- `main`(`argv`) — can be rejected with the error "Refused" — it delegates to `build_fold`, which enforces that precondition; can be rejected with the error "Refused" — it delegates to `standin_range_from`, which enforces that precondition; can be rejected with the error "Refused" — it delegates to `check_one_image`, which enforces that precondition

### Notation

`implemented` — the operation exists in the code; every machine-written row carries it.

Tags: `[implemented, stated-failure]` — the operation is stated to fail with a named error — a behaviour it has, and one this analysis did not settle as prevented.
`[stated-failure]` on the card above and `[implemented, stated-failure]` on a row below are one state.

On the cards: `no requirement inferred` — no requirement on this page is about the operation. Either nothing was decided about it, or what was decided is not addressed to a caller (see `internal`); neither means nothing is needed. Where the analysis could not finish, the description above says so by name. Ids in the machine-managed sections below are assigned per run and are not stable references; cite the requirement's sentence.

### Requirements

#### gen-rowfind-fold.build_fold <!-- predictable:group -->

##### REQ-0001 [stated-failure]
Calling `build_fold` can fail with the error `Refused`.

<!-- predictable:inferred -->

<!-- predictable:subject=«gen-rowfind-fold».build_fold -->

##### REQ-0004 [stated-failure]
Calling `build_fold` can be rejected with the error "Refused" — it delegates to `check_one_image`, which enforces that precondition.

<!-- predictable:inferred -->

<!-- predictable:subject=«gen-rowfind-fold».build_fold -->

#### gen-rowfind-fold.check_one_image <!-- predictable:group -->

##### REQ-0002 [stated-failure]
Calling `check_one_image` can fail with the error `Refused`.

<!-- predictable:inferred -->

<!-- predictable:subject=«gen-rowfind-fold».check_one_image -->

#### gen-rowfind-fold.standin_range_from <!-- predictable:group -->

##### REQ-0003 [stated-failure]
Calling `standin_range_from` can fail with the error `Refused`.

<!-- predictable:inferred -->

<!-- predictable:subject=«gen-rowfind-fold».standin_range_from -->

#### gen-rowfind-fold.main <!-- predictable:group -->

##### REQ-0005 [stated-failure]
Calling `main` can be rejected with the error "Refused" — it delegates to `build_fold`, which enforces that precondition.

<!-- predictable:inferred -->

<!-- predictable:subject=«gen-rowfind-fold».main -->

##### REQ-0006 [stated-failure]
Calling `main` can be rejected with the error "Refused" — it delegates to `standin_range_from`, which enforces that precondition.

<!-- predictable:inferred -->

<!-- predictable:subject=«gen-rowfind-fold».main -->

##### REQ-0007 [stated-failure]
Calling `main` can be rejected with the error "Refused" — it delegates to `check_one_image`, which enforces that precondition.

<!-- predictable:inferred -->

<!-- predictable:subject=«gen-rowfind-fold».main -->
