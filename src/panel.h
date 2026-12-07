#pragma once
// Logging and language for every module (the capture and grade files carried over from RE5 Photo Mode call these).
namespace panel {
void log_line(const char *line);
bool verbose_log();
bool korean();
inline const char *tr(const char *english, const char *korean_text) { return korean() ? korean_text : english; }
}
