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
| `run` | editor | `language` (`c`, `cpp`, `python`, `rust`, `go`), `code`, optional `input` (default: the `// input: ...` comment) and `function` |
| `cancel` | editor, page | with `--serve` only; with `--stdio` alone, send SIGTERM and start a new process |
| `move` | editor | `by`: steps forward, or back if negative. With `--serve` only |
| `show` | editor | asks how many pages are open; the answer is `pages`. With `--serve` only |
| `step` | page | `step` (from 0) and `line`: where the page is |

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

`function`, `language`, `code`, optional `warning`, and `steps`. Each step has:

- `line` in the answer, from 1; 0 when it is outside the answer
- `function`, `narration`, `stack` (innermost first), optional `stdout`
- `vars`: `name`, `type`, `value`, `changed`
- `watches`: the values the model wants shown next to the drawing
- `scenes`: the structures to draw, main one first

A scene has `title`, `type`, `layout` (`ARRAY`, `GRID`, `LINKED_LIST`, ...), `cells` (`label`, `value`, `prev`, `changed`, `fields`), `pointers` (`label`, `at`), and optional `window`, `focus`, `compare`. Grids and linked structures also have `nodes` and `edges`. crix says what to draw; the page decides where.
