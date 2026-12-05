#ifndef FEATHEROS_USER_DESKTOP_SHELL_SCORE_H
#define FEATHEROS_USER_DESKTOP_SHELL_SCORE_H

#include <string_view>

namespace FeatherOS::Desktop::Shell
{

constexpr int ScoreWhole = 100;
constexpr int ScorePrefix = 90;
constexpr int ScoreWord = 75;
constexpr int ScoreInside = 55;
constexpr int ScoreSpread = 20;

// The prototype's qScore. Case is folded for ASCII only, and the length and the window of the
// spread match count bytes (a query of under three code points scores 0 unless it is inside).
int QScore(std::string_view query, std::string_view text);

} // namespace FeatherOS::Desktop::Shell

#endif
