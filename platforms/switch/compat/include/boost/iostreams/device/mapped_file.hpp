#pragma once
// Minimal mapped_file_source subset: reads the whole file into memory.
// PSD files are not on the Maitetsu hot path; correctness over mmap.
#include <cstdio>
#include <string>
#include <vector>
namespace boost {
namespace iostreams {
class mapped_file_source {
public:
    using iterator = const char *;
    mapped_file_source() = default;
    explicit mapped_file_source(const std::string &path) { open(path); }
    bool open(const std::string &path) {
        close();
        FILE *f = std::fopen(path.c_str(), "rb");
        if(!f)
            return false;
        std::fseek(f, 0, SEEK_END);
        long n = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if(n < 0) {
            std::fclose(f);
            return false;
        }
        data_.resize(static_cast<size_t>(n));
        size_t got = n ? std::fread(data_.data(), 1, data_.size(), f) : 0;
        std::fclose(f);
        if(got != data_.size()) {
            data_.clear();
            return false;
        }
        return true;
    }
    void close() { data_.clear(); }
    bool is_open() const { return !data_.empty(); }
    const char *data() const { return data_.data(); }
    size_t size() const { return data_.size(); }
    iterator begin() const { return data_.data(); }
    iterator end() const { return data_.data() + data_.size(); }

private:
    std::vector<char> data_;
};
} // namespace iostreams
} // namespace boost
