# Labeling guide

Each label says what the renderer should **do** with a variable, independent of
language.

## File
`{"source": path, "vars": {key: label}, "primary": {fn: [vars]}}`, where
`label = {"layout", "display", "target"?, "source"?, "uncertain"?}`.
`model/data/labels.py` defines the classes and a schema check.

## Keys
`"var"` applies in every function. `"function::var"` (bare function name, e.g.
`bubble_sort::n`) applies only while that function runs and overrides the bare
key. Variables of caller frames that crix shows in a callee's steps keep the
label of the function that declares them. Variables crix captures but that
aren't labeled (`(Return Value)`, adapter internals, `args`) are skipped in
scoring.

## Outputs
| Output | Granularity | Values |
|---|---|---|
| `primary` | per function: `{fn: [acceptable vars]}` | the structure the scene shows while `fn` runs |
| `layout` | per variable | `SCALAR`, `ARRAY`, `GRID`, `LINKED_LIST`, `BINARY_TREE`, `NARY_TREE`, `GRAPH`, `STACK`, `QUEUE`, `HEAP`, `MAP_SET` |
| `display` | per variable | `STRUCTURE`, `NODE_MARKER`, `INDEX_MARKER`, `RANGE_BOUND`, `WATCH`, `HIDE` |
| `target` | marker / range variables only | name of the structure variable it points into or indexes |

`source` records who proposed a label (`lsp`, `trace`, `static`; `autolabel` on
real labels proposed before review). Hand-reviewed labels have no `source`.

## Layout
The structure reachable from the variable, i.e. which layout builder draws it.

- `ARRAY`: array / list / vector / slice, or a pointer / reference / parameter to
  one (a C `int *a` that is subscripted is an `ARRAY`).
- `GRID`: an array of arrays, drawn row by row. Rows may differ in length (a
  triangle, a list of result rows): short rows are padded. Not for neighbour
  lists (`GRAPH`) or hash buckets (`MAP_SET`).
- `LINKED_LIST`, `BINARY_TREE`, `NARY_TREE`: a node handle (head, root **and**
  walkers) of nodes with 1, 2, or a list of self-typed links.
- `GRAPH`: adjacency lists, or vertex objects with arbitrary edges.
- `STACK` / `QUEUE`: an array or list used only LIFO / FIFO (including a ring
  buffer), or the language's stack / queue / deque type.
- `HEAP`: a binary heap in an array (children at 2i+1, 2i+2) or the language's
  heap type (`priority_queue`, `BinaryHeap`, `heapq`).
- `MAP_SET`: hash tables, dicts, maps and sets, including bucket arrays.
- `SCALAR`: everything else (numbers, flags, strings used as text, plain structs).

Recursion is not a layout: the call stack already shows it, so a parameter that
only drives recursion (`factorial(n)`) is `SCALAR` / `HIDE`.

Strings are `SCALAR` when used as text (compared, split, printed, a map key). A
string the code reads by position (`s[i]`, `s[l:r]`) is an `ARRAY`, in the
function that does so and in a caller that hands it over, so that its markers
have something to point into.

## Display
- `STRUCTURE`: draw it. The primary structure and auxiliary ones (visited
  arrays, BFS queues, result lists). Not for the cases under `HIDE`.
- `NODE_MARKER`: a handle that walks or creates nodes of another variable's
  structure (`cur`, `slow`, `fast`, `prev`, a new node). `target` = the owner
  (`head`, `root`, the vertex or bucket array).
- `INDEX_MARKER`: an integer index into an array (`i`, `j`, `mid`, `top`).
  `target` = the array it indexes, which is not always the primary. The value
  itself must be the position: `x` in `cnt[x]` is one, `c` in `cnt[c - 'a']` is not.
- `RANGE_BOUND`: one end of an active range (`lo`/`hi`, `left`/`right`, queue
  `head`/`tail`). `target` = the array. This includes both ends of a sliding
  window (`l` and `r` only move forward and the code uses `r - l`), but not nested
  loops (`for j = i ..`), which are two `INDEX_MARKER`s. The bounds of a binary
  search over possible answers are `RANGE_BOUND` without a target.
- `WATCH`: a scalar worth showing next to the scene: accumulated (`+=`,
  `max`/`min`) or printed results, found indices, counts (`cnt++` away from a loop
  header), text that is built up and returned, the final answer (`_result`), and
  the value a binary search over possible answers tries (`mid`).
- `HIDE`: temporaries, constants, loop counters that index nothing, and
  - inputs that are only read (a search key, a value to insert);
  - sizes, also when they are used once as a position (`n` in `dp[n]`);
  - tables of moves (`dirs = {-1, 0, 1, 0, -1}`) and the counter that walks them;
  - one record taken from a container and read by fixed positions (`e` in
    `for e in edges`, `e[0]`, `e[1]`): its layout stays `ARRAY`;
  - Go's unnamed result (`~r0`), a copy of what the function returns.

## Primary
The variable whose structure the scene shows while that function runs: the
function's structure parameter, otherwise the structure most markers point into.
Several acceptable names are allowed. Only structures (non-`SCALAR` layouts) can
be primary. Omit a function to leave it unscored.

## Where labels come from
- **Real programs** (`real_labels/`): hand-reviewed. Test set only, never used
  for training or model selection.
- **Reviewed programs** (`reviewed_labels/`): 60 LeetCode test programs,
  pre-filled by `autolabel.py`, corrected by Claude, then checked by a person
  (at least the open questions) in the page `review.py` writes. Test set only.
- **New corpora** (LeetCode): `autolabel.py`, deterministic rules from the
  program's SCIP index (the indexers behind the LSIF dumps) plus the trace.
  Labels it cannot settle are marked `uncertain`.

The cases the guide left open (uneven grids, strings, windows, counts, sizes,
records, move tables) were settled on 2026-12-22, after comparing the labeller
with Claude Sonnet on 199 training programs (`sonnet_label.py`).

`autolabel.py` was revised on 2026-12-22 after reading the 60 reviewed programs;
the fixes were checked on training programs and `real_labels/`. So agreement of
the labeller with either hand-checked set is not an independent measure of it.
