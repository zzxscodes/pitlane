#pragma once

// 适配器注册与工厂。系统 conf 里的 adapter 名字决定创建哪一家柜台的
// LiveMd / LiveTd；适配器私有配置仍由各自目录下的 config.hpp 解析。
//
// 新增适配器时只需在本文件的工厂分派里登记，并在 adapters/<name>/factory.cpp
// 里提供 make 函数；角色层和 main 不感知任何柜台类型。

#include "gateway.hpp"

#include "pitlane/desk/session.hpp"

#include <memory>
#include <string>

namespace pitlane {
namespace trading {

// 宿主关心的公共配置。适配器自己的连接参数、账号和密码不在这里，
// 由各自工厂在创建客户端时读取自己的 conf。
struct AdapterCfg {
    std::string adapter;
    std::string account;  // 展示用账号标识（investor/account/资金账号）
    int acct{1};
    bool recover_cancel_orphans{false};
    int recover_timeout_ms{15000};
    int recover_orphan_grace_ms{0};
    bool catalog{true};
};

// 读取适配器 conf 中宿主需要的公共键；文件打不开或必填键缺失时返回 false。
bool adapter_conf_common(const char* adapter, const char* conf_path, AdapterCfg& out, std::string& err);

// 创建行情/交易客户端。失败时返回 nullptr 并在 err 里写明原因。
std::unique_ptr<LiveMd> adapter_make_md(const char* adapter, const char* conf_path, const Account& acct,
                                        std::string& err);
std::unique_ptr<LiveTd> adapter_make_td(const char* adapter, const char* conf_path, const Account& acct,
                                        std::string& err);

}  // namespace trading
}  // namespace pitlane
