// Which of CRIX's languages a piece of code is in, from how it looks.

export const LANGUAGES: Record<string, string> = { python: "Python", cpp: "C++", c: "C", rust: "Rust", go: "Go (experimental)" };

const count = (code: string, signs: RegExp[]) => signs.filter((s) => s.test(code)).length;

// Undefined when nothing tells, or when it is a language CRIX does not run.
export function guessLanguage(source: string): string | undefined {
  // Words in comments and texts say nothing about the language.
  const code = source
    .replace(/"""[\s\S]*?"""|'''[\s\S]*?'''|\/\*[\s\S]*?\*\//g, " ")
    .replace(/"(?:\\.|[^"\\\n])*"/g, '""')
    .replace(/\/\/.*$/gm, "")
    .replace(/^\s*#(?!\s*(?:include|define|pragma|if|endif|\[|!\[)).*$/gm, "");

  if (/^\s*(?:pub(?:\([^)]*\))?\s+)?fn\s+\w+|^\s*impl\b.*\{|\blet\s+mut\b/m.test(code)) return "rust";
  if (/^\s*func\s*(?:\([^)]*\)\s*)?\w+\s*\(|^\s*package\s+\w+\s*$|^\s*type\s+\w+\s+struct\b/m.test(code)) return "go";
  if (/^\s*(?:async\s+)?def\s+\w+\s*\(|^\s*class\s+\w+\s*(?:\([^)]*\))?\s*:\s*$|^\s*from\s+[\w.]+\s+import\b/m.test(code)) return "python";
  // A script without functions: "n = int(input())", "for i in range(n):".
  if (/^\s*(?:for\b.*\bin\b|while\b|if\b).*:\s*$|^\s*print\s*\(|\binput\s*\(\s*\)/m.test(code) && !/[;{]\s*$|\b(?:let|var|const|func)\b/m.test(code)) return "python";
  // Java, C# and JavaScript have braces too.
  if (/\b(?:public|private|protected)\s+[\w<]|\bfunction\b|=>|\b(?:const|let|var)\s+\w+\s*=(?!=)/.test(code)) return undefined;
  if (count(code, [
    /::|\bnullptr\b|\btemplate\s*<|\busing\s+namespace\b|\boperator\b/,
    /\b(?:class|namespace)\s+\w+|\b(?:public|private|protected)\s*:/,
    /\b(?:vector|string|unordered_\w+|map|set|pair|queue|stack|priority_queue|deque)\s*[<&]|\bstring\s+\w+/,
    /\bauto\s*[&*]?\s*[\w[]|\bnew\s+\w+|\b(?:static|dynamic)_cast\b/,
    /#\s*include\s*<(?:\w+|bits\/stdc\+\+\.h)>/,
    /\w\s*&\s*\w+\s*[,)]\s*(?:\{|\w)/,
  ])) return "cpp";
  if (/#\s*(?:include|define)\b|^\s*(?:static\s+|const\s+|unsigned\s+|struct\s+)*\w+[\s*]+\w+\s*\([^;{}]*\)\s*\{/m.test(code)) return "c";
  return undefined;
}
