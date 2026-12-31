#ifndef CRIX_ANSWER_LINES_H
#define CRIX_ANSWER_LINES_H

#include <string>

// Where the user's answer stands in the program that runs, and that program's line
// numbers in the user's terms.
class AnswerLines {
public:
  AnswerLines() = default;
  AnswerLines(const std::string &program, const std::string &answer);

  // Whether the answer is in the program, as whole lines.
  bool found() const { return m_before >= 0; }
  // A line of the program as the answer's (1-based), 0 if it is not one of its lines.
  int line(int program_line) const;
  // Replaces the program's path (`path`:12) by the answer's line, for a reader who knows only that.
  std::string text(std::string message, const std::string &path) const;
  // The same for what a compiler prints, which has line numbers beside the code too.
  std::string compiler_text(const std::string &message, const std::string &path) const;

private:
  int m_before = -1, m_count = 0;   // lines before the answer's first, and its own
};

#endif  // CRIX_ANSWER_LINES_H
