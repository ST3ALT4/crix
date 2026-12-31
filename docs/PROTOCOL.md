# Messages

One set of JSON messages connects the engine, the web page and editors.

| Command | Who talks | How |
|---|---|---|
| `crix --stdio` | an editor and the engine | one JSON object per line on stdin and stdout |
| `crix --serve [answer]` | the page and the engine | localhost, address printed on stdout; without an answer the page sends the code |
| `crix --serve --stdio` | an editor, the page and the engine | both; crix exits when stdin closes |

The engine runs in the sandbox (README) unless crix got `--no-sandbox`. If there can be no sandbox, crix says why on stderr and exits with 1 before any message.

`--serve` listens on 127.0.0.1 only, on a free port. Every request needs the random token from the address. The page gets messages from `GET /events` (server-sent events) and sends them to `POST /message` with the token in an `X-Crix-Token` header. A page that opens late gets the last state. The token is what keeps other sites from running code here: whoever has the address can. A message over 1 MB is refused (HTTP 400).

## To crix

| `type` | From | Fields |
|---|---|---|
| `run` | editor, page | `language` (`c`, `cpp`, `python`, `rust`, `go`), `code`, optional `input` (default: the `// input: ...` comment), `function`, `edits`, `stdin` (for a program, which reads it, instead of `input`; default: the `// stdin:` comment when the code has a `main` of its own) and, with `--serve`, `result`: true to get the `result` as well as the page. From the page only when no editor is connected (else HTTP 409), and without `edits` and `result` |
| `check` | editor, page | the fields of `run`, and optional `reference` and `generator` (each `language` and `code`), `expected` (output of the example), `any_order`, and `strict`: true to leave out inputs less regular than the example. Looks for an input on which the answer fails; the `result` is of that input, or of the example if there is none, and has a `check`. With `--serve` it may have the number of a `run` instead of `code`: that code is searched again, from its first example |
| `rerun` | page, editor | `run`, `input` or `stdin`, and `edits`: runs the last answer again with these; the code stays the same |
| `cancel` | editor, page | with `--serve` only; with `--stdio` alone, send SIGTERM and start a new process |
| `move` | editor | `by`: steps forward, or back if negative, among those the page stops at. With `--serve` only |
| `page` | editor | asks for the page itself, to show it without the address; the answer is `page`. With `--serve` only |
| `show` | editor | asks how many pages are open; the answer is `pages`. With `--serve` only |
| `step` | page | `run`, `step` (from 0), `line` that just ran and `text`, the sentence about it: where the page is |

An edit puts a value into the running program just before a step's line: `step` (of the whole trace: `first` + the step's place in `steps`), `name` (a variable of the running function, or an element: `nums[2]`, `grid[0][1]`) and `value` (one number, character, string, true, false or null; anything else is refused). At most 100 edits are read.

The VS Code extension shows the page in a tab of its own: it asks for the `result`, asks for the `page` when crix is `ready` (on Windows crix is in WSL, where the address may not be reachable), passes `stage`, `result` and `error` on to it, and the page's `rerun`, `check` and `cancel` back. The page then says `open` when it is loaded, and gets `hello` and the last state.

With `--serve`, every `run` gets a number, and `stage`, `result` and `error` carry it as `run`. Its reruns keep it, because their code is the same. A page sends back the number of the result it shows: a `rerun` or `step` about older code is refused (HTTP 409), and the page lets nobody change such a result.

With `--serve`, a `run` replaces one that is under way. With `--stdio` alone it waits its turn.

## From crix

| `type` | Fields |
|---|---|
| `ready` | `url` of the page, and `version` of crix (editor, `--serve`) |
| `hello` | `editor`: whether one is connected; `answer`: the `language`, `code`, `input` and `function` of the last `run`, with the input of its last rerun, absent when there was none (page). `input` and `function` are left out when empty |
| `stage` | `stage`: `check`, `found` (with `--stdio` alone; has the failing `input` or `stdin`), `harness`, `lsp`, `compile`, `trace`, `plan` |
| `result` | the whole run, below. With `--serve` an editor gets it only if its `run` asked |
| `error` | `stage` that failed and `message`. The stage is `message` (not a message crix knows), `input` (no code, language or example input), `model`, `check` (it did not run: the answer, the reference or the generator does not compile), `harness`, `compile` or `trace`; with `--serve` also `cancelled` and `engine` (the engine died) |
| `pages` | `open`: number of open pages |
| `page` | `html`: the whole page, one file |
| `step`, `move` | passed on between page and editor |

## `result`

`function`, `language`, `code`, optional `answer` (what the function gave back), `input` or `stdin`, `first`, `check` (below), `edits` (as asked, with `applied`, and the value `before` and `after` where the trace shows it), optional `ended` and `steps`. A step shows the state before its `line` runs. Each step has:

- `line` in the answer, from 1; 0 when it is outside the answer
- `stack` (functions of the answer that are running, innermost first), optional `stdout`
- `returned`: what the call that ended just before this step gave back, where the debugger tells
- `vars`: `name`, `type`, `value`, `changed`, and `outer` when it belongs to the caller
- `watches`: the values the model wants shown next to the drawing
- `scenes`: the structures to draw, main one first

`ended` is there when the answer did not run to its end: `how` (`crashed`; `stalled`: one line took more than 20 seconds; `step limit`), the `line` it was on and, for a crash, the `reason`. The last step of a crash shows the state it crashed in.

`check` has `found`, `tried` (number of inputs), `compared` (with a reference or an expected output, not only for crashes) and optional `note`. When something was found: `how` (`wrong`, `crash`, `endless`), `example` (it is the example itself), `step` (place in `steps` to look at first), `expected` and `got` (`wrong`), `reason` and `line` (the others, and undefined arithmetic behind a wrong output), `passes` (a similar input that works), and `doubt`: why the problem may rule the input out.

A scene has `title`, `type`, `layout` (`ARRAY`, `GRID`, `LINKED_LIST`, ...), `pointers` (`label`, `at`), and optional `window`, `focus`, `compare`, and `total` when it has more values than were read (256). Its values come in one of three forms: a table (`GRID`) has `rows`, a list of rows of texts, all of one length, `""` where a row has no such cell; a linked structure has `nodes` and `edges`; every other layout has `cells` (`label`, `value`, `prev`, `changed`, `fields`), and a heap has all of `cells`, `nodes` and `edges`. Linked structures also have `null` when the variable points nowhere; a node's `id` is its address where the debugger gives one. Tables also have `focusRow`, `focusCol` and `focusNames` (the row and the column variable; only the row when the code does not index a cell), and `rowMarkers` (`label`, `at`): every variable the code uses as a row index, while it is on a row. All structures of the plan are there, not only those a page has room for. A pair or tuple reads `(10, 0)` in every language, in `value`, `prev` and a node's `label`; a struct of plain values reads `{x: 1, y: 2}`. A node is `loose` when only a marker leads to it, not the variable itself. The layout `RECURSION` lists the calls under way, for steps with no structure. crix says what to draw; the page decides where, and writes the sentences.
