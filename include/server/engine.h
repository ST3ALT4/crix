#ifndef CRIX_ENGINE_H
#define CRIX_ENGINE_H

// `crix --stdio`: traces answers for an editor or for the web page's server.
// One JSON message per line on stdin and stdout; docs/PROTOCOL.md lists them.

#include "runtime/harness_generator.h"
#include "runtime/trace_pipeline.h"
#include "visualizer/visualizer_config.h"

#include <json/json.h>
#include <string>

// Reads `run` messages until stdin closes, one run at a time. To cancel a run,
// send SIGTERM: the engine removes its temporary files and exits.
int run_engine(const VisualizerConfig &cfg);

// One line of JSON, without the newline.
std::string json_line(const Json::Value &v);
// False if `line` is not a JSON object.
bool parse_message(const std::string &line, Json::Value &out);

// The `run` message for an answer, and back. False with `error` set if the
// message has no code, language or input.
std::string run_message(const HarnessSpec &answer);
bool answer_from_message(const Json::Value &msg, HarnessSpec &answer, std::string &error);

// The `edits` of a `run` message; malformed ones are left out.
std::vector<MidRunOverride> edits_from_message(const Json::Value &msg);

// How many lines the harness puts before the answer's first line; -1 if the
// answer is not in it as whole lines.
int answer_line_offset(const std::string &harness, const std::string &answer);

// The `result` message. Lines are the answer's (1-based), 0 = in the harness.
Json::Value result_message(const TracePipelineResult &res, const HarnessSpec &answer, int line_offset);

#endif // CRIX_ENGINE_H
