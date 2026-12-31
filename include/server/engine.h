#ifndef CRIX_ENGINE_H
#define CRIX_ENGINE_H

// `crix --stdio`: traces answers for an editor or for the web page's server.
// One JSON message per line on stdin and stdout; docs/PROTOCOL.md lists them.

#include "check/checker.h"
#include "runtime/answer_lines.h"
#include "runtime/harness_generator.h"
#include "runtime/trace_pipeline.h"

#include <json/json.h>
#include <string>

// Reads `run` and `check` messages until stdin closes, one run at a time. To cancel a run,
// send SIGTERM: the engine removes its temporary files and exits.
int run_engine(const TracePipelineConfig &defaults, const std::string &model_dir);

// One line of JSON, without the newline.
std::string json_line(const Json::Value &v);
// False if `line` is not a JSON object.
bool parse_message(const std::string &line, Json::Value &out);

// The `run` message for an answer, and back. False with `error` set if the
// message has no code, language or input.
Json::Value run_message(const HarnessSpec &answer);
bool answer_from_message(const Json::Value &msg, HarnessSpec &answer, std::string &error);

// What a `check` message asks for.
bool task_from_message(const Json::Value &msg, crix::check::Task &task, std::string &error);

// The `edits` of a `run` message; malformed ones are left out.
std::vector<MidRunOverride> edits_from_message(const Json::Value &msg);

// The `result` message. Lines are the answer's (1-based), 0 = in the harness.
Json::Value result_message(const TracePipelineResult &res, const HarnessSpec &answer, const AnswerLines &lines);

#endif // CRIX_ENGINE_H
