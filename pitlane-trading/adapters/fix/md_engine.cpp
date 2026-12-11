#include "md_engine.hpp"

#include <cstddef>
#include <string>

namespace pitlane {
namespace trading {

bool FixMdEngine::set_up() {
    if (!MdEngine::set_up()) return false;
    inst_ = InstMap{};
    next_name_ = 1;
    for (std::size_t i = 0; i < acct_.instruments.size() && next_name_ <= static_cast<uint32_t>(InstMap::kMax); ++i) {
        if (inst_.add(acct_.instruments[i].c_str(), next_name_)) ++next_name_;
    }
    if (seats_)
        for (int i = 0; i < inst_.n; ++i)
            if (inst_.name[i] != 0) seats_->add(inst_.name[i], inst_.code[i]);
    return true;
}

bool FixMdEngine::request_subscribe(const char* code) {
    if (!code || !*code) return false;
    if (inst_.find(code) != 0) return true;
    if (next_name_ > static_cast<uint32_t>(InstMap::kMax)) return false;
    const uint32_t name = next_name_;
    if (!inst_.add(code, name)) return false;
    ++next_name_;
    if (seats_) seats_->add(name, code);
    return true;
}

bool FixMdEngine::request_unsubscribe(const char* code) {
    if (!code || !*code) return false;
    const uint32_t name = inst_.find(code);
    if (name == 0) return true;
    inst_.remove(code);
    if (seats_) seats_->remove(name);
    return true;
}

bool FixMdEngine::request_unsubscribe_name(uint32_t name) {
    if (name == 0) return false;
    for (int i = 0; i < inst_.n; ++i) {
        if (inst_.name[i] == name) {
            const std::string code = inst_.code[i];
            return request_unsubscribe(code.c_str());
        }
    }
    return true;
}

bool FixMdEngine::subscribe(const char* const* codes, int n) {
    bool ok = true;
    for (int i = 0; i < n; ++i) ok = request_subscribe(codes[i]) && ok;
    return ok;
}

}  // namespace trading
}  // namespace pitlane
