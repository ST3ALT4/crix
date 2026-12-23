# Messages

One set of JSON messages connects the engine, the web page and editors.

| Command | Who talks | How |
|---|---|---|
| `crix --stdio` | an editor and the engine | one JSON object per line on stdin and stdout |
| `crix --serve <answer>` | the page and the engine | localhost, address printed on stdout |
| `crix --serve --stdio` | an editor, the page and the engine | both; crix exits when stdin closes |

`--serve` listens on 127.0.0.1 only, on a free port. Every request needs the random token from the address. The page gets messages from `GET /events` (server-sent events) and sends them to `POST /message` with the token in an `X-Crix-Token` header. A page that opens late gets the last state.

## To crix

| `type` | From | Fields |
|---|---|---|
| `run` | editor | `language` (`c`, `cpp`, `python`, `rust`, `go`), `code`, optional `input` (default: the `// input: ...` comment), `function` and `edits` |
| `rerun` | page, editor | `input` and `edits`: runs the last answer again with these. The page cannot send code |
| `cancel` | editor, page | with `--serve` only; with `--stdio` alone, send SIGTERM and start a new process |
| `move` | editor | `by`: steps forward, or back if negative, among those the page stops at. With `--serve` only |
| `show` | editor | asks how many pages are open; the answer is `pages`. With `--serve` only |
| `step` | page | `step` (from 0), `line` that just ran and `text`, the sentence about it: where the page is |

An edit puts a value into the running program just before a step's line: `step` (of the whole trace: `first` + the step's place in `steps`), `name` (a variable of the running function, or an element: `nums[2]`, `grid[0][1]`) and `value` (one number, character, string, true, false or null; anything else is refused).

The VS Code extension shows the page in a tab of its own: it takes the page from the address in `ready`, passes `stage`, `result` and `error` on to it, and the page's `rerun` and `cancel` back. The page then says `open` when it is loaded, and gets `hello` and the last state.

With `--serve`, a `run` replaces one that is under way. With `--stdio` alone it waits its turn.

## From crix

| `type` | Fields |
|---|---|
| `ready` | `url` of the page (editor, `--serve`) |
| `hello` | `editor`: whether one is connected (page) |
| `stage` | `stage`: `harness`, `lsp`, `compile`, `trace`, `plan` |
| `result` | the whole run, below |
| `error` | `stage` that failed and `message` |
| `pages` | `open`: number of open pages |
| `step`, `move` | passed on between page and editor |

## `result`

`function`, `language`, `code`, optional `answer` (what the function gave back) and `warning`, `input`, `first`, `edits` (as asked, with `applied`, and the value `before` and `after` where the trace shows it), and `steps`. A step shows the state before its `line` runs. Each step has:

- `line` in the answer, from 1; 0 when it is outside the answer
- `function`, `narration`, `stack` (innermost first, only functions of the answer), optional `stdout`
- `returned`: what the call that ended just before this step gave back, where the debugger tells
- `vars`: `name`, `type`, `value`, `changed`, and `outer` when it belongs to the caller
- `watches`: the values the model wants shown next to the drawing
- `scenes`: the structures to draw, main one first

A scene has `title`, `type`, `layout` (`ARRAY`, `GRID`, `LINKED_LIST`, ...), `cells` (`label`, `value`, `prev`, `changed`, `fields`), `pointers` (`label`, `at`), and optional `window`, `focus`, `compare`. Linked structures and heaps also have `nodes` and `edges`, and `null` when the variable points nowhere; a node's `id` is its address where the debugger gives one. Grids have `nodes`, `rows`, `cols`, `focusRow`, `focusCol` and `focusNames` (the row and the column variable; only the row when the code does not index a cell). A node is `loose` when only a marker leads to it, not the variable itself. The layout `RECURSION` lists the calls under way, for steps with no structure. crix says what to draw; the page decides where, and writes the sentences (`narration` is a short line for clients that write none).
