#pragma once
#include <regex>
#include <string>
namespace boost {
using regex = std::regex;
using smatch = std::smatch;
using cmatch = std::cmatch;
using std::regex_match;
using std::regex_replace;
using std::regex_search;
} // namespace boost
