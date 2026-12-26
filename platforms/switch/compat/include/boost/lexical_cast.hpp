#pragma once
#include <sstream>
#include <stdexcept>
#include <string>
namespace boost {
class bad_lexical_cast : public std::bad_cast {
public:
    const char *what() const noexcept override { return "bad lexical cast"; }
};
template <typename Target, typename Source>
Target lexical_cast(const Source &src) {
    std::stringstream ss;
    ss << src;
    Target out{};
    ss >> out;
    if(ss.fail())
        throw bad_lexical_cast();
    return out;
}
} // namespace boost
