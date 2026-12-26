// environ/PatchLayers.h and DataFolder.h by themselves: a command and what goes with it (fields by \x1f) on each line, an answer on each line. "plan",
// "cache", "place", "write" and "open folder" beside the commands of the hosts.
#include "PatchLayers.h"
#include <iostream>
int main() {
    auto &c = patches::Commands::shared();
    for(std::string line; std::getline(std::cin, line);) {
        if(!line.empty() && line.back() == '\r') line.pop_back();
        const size_t i = line.find('\x1f');
        const std::string command = line.substr(0, i);
        std::string given = i == std::string::npos ? "" : line.substr(i + 1);
        for(auto &x : given) if(x == '\x1f') x = '\n';
        if(command == "plan") {
            std::string s;
            for(const auto &m : c.plan())
                s += std::string(s.empty() ? "" : ",") + "[" + patches::Json::quoted(m.path) + "," + patches::Json::quoted(m.container) + "," + std::to_string(m.offset) + "," + std::to_string(m.size) + "," + std::to_string(m.level) + "]";
            std::cout << "[" << s << "]" << std::endl;
        } else if(command == "archives") {
            std::string s;
            for(const auto &a : c.desktop().archives) s += (s.empty() ? "" : ",") + patches::Json::quoted(a.name);
            std::cout << "[" << s << "]" << std::endl;
        } else if(command == "cache") std::cout << patches::Json::quoted(c.cache()) << std::endl;
        else if(command == "open folder") {
            const size_t n = given.find('\n');
            DataFolder::open(given.substr(0, n), given.substr(n + 1));
            std::cout << "1" << std::endl;
        } else if(command == "place") std::cout << patches::Json::quoted(DataFolder::place(given)) << std::endl;
        else if(command == "write") std::cout << (DataFolder::mayWrite(given) ? "true" : "false") << std::endl;
        else std::cout << c.run(command, given) << std::endl;
    }
}
