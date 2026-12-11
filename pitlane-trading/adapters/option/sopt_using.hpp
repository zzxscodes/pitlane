#pragma once

// 股票期权 SDK 的类/结构体都在 namespace ctp_sopt 里。这个头由构建系统
// 强制包含在复用同一份 CTP 适配器源码之前，使源码里的无限定名解析到
// 期权命名空间；类名由编译定义改写，避免与期货适配器的符号冲突。

#include "ThostFtdcUserApiStruct.h"

using namespace ctp_sopt;
