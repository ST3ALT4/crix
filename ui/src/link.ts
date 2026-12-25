// The page's connection to CRIX: the server that sent it, or the VS Code
// extension whose tab it is in. The messages are the same.
import type { Message } from "./protocol";

export interface Link {
  send: (m: object) => Promise<string>; // what went wrong, "" if nothing did
  close: () => void;
}

declare const acquireVsCodeApi: (() => { postMessage: (m: object) => void }) | undefined;

export function connect(receive: (m: Message) => void, connected: (yes: boolean) => void): Link {
  if (typeof acquireVsCodeApi === "function") {
    const api = acquireVsCodeApi();
    const onmessage = (e: MessageEvent) => receive(e.data);
    window.addEventListener("message", onmessage);
    connected(true);
    api.postMessage({ type: "open" }); // now it can be told where things stand
    return { send: async (m) => (api.postMessage(m), ""), close: () => window.removeEventListener("message", onmessage) };
  }
  const token = new URLSearchParams(location.search).get("token") ?? "";
  const events = new EventSource(`/events?token=${encodeURIComponent(token)}`);
  events.onopen = () => connected(true);
  events.onerror = () => connected(false);
  events.onmessage = (e) => receive(JSON.parse(e.data));
  return {
    send: (m) => fetch("/message", { method: "POST", headers: { "X-Crix-Token": token }, body: JSON.stringify(m) })
      .then(async (r) => (r.ok ? "" : (await r.text()).trim()), () => "CRIX did not take the message. The code or the input may be too long."),
    close: () => events.close(),
  };
}
