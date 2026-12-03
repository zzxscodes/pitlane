#include "app/cli.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace trading_app {

void parse_args(int argc, char** argv, Options& out) noexcept {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--full") == 0)
            out.full = true;
        else if (std::strcmp(argv[i], "--serve") == 0)
            out.serve = true;
        else if (std::strcmp(argv[i], "--bench-hot") == 0)
            out.bench = true;
        else if (std::strcmp(argv[i], "--backtest") == 0)
            out.backtest = true;
        else if (std::strcmp(argv[i], "--research") == 0)
            out.research = true;
        else if (std::strcmp(argv[i], "--mp") == 0)
            out.mp = true;
        else if (std::strcmp(argv[i], "--restart") == 0)
            out.restart = true;
        else if (std::strcmp(argv[i], "--reset-desk") == 0)
            out.reset_desk = true;
        else if (std::strcmp(argv[i], "--role") == 0 && i + 1 < argc)
            out.role = argv[++i];
        else if (std::strcmp(argv[i], "--seat") == 0 && i + 1 < argc)
            out.role_seat = static_cast<int>(std::strtol(argv[++i], nullptr, 10));
        else if (std::strcmp(argv[i], "--gw-id") == 0 && i + 1 < argc)
            out.role_gw = argv[++i];
        else if (std::strcmp(argv[i], "--adapter-conf") == 0 && i + 1 < argc)
            out.role_adapter_conf = argv[++i];
        else if (std::strcmp(argv[i], "--gw-seq") == 0 && i + 1 < argc)
            out.role_cmd_seq = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (std::strcmp(argv[i], "--cluster") == 0 && i + 1 < argc)
            out.cluster_conf = argv[++i];
        else if (std::strcmp(argv[i], "--md-export") == 0 && i + 1 < argc)
            out.md_export_src = argv[++i];
        else if (std::strcmp(argv[i], "--tape") == 0 && i + 1 < argc)
            out.tape_path = argv[++i];
        else if (std::strcmp(argv[i], "--record") == 0 && i + 1 < argc)
            out.record_path = argv[++i];
        else if (std::strcmp(argv[i], "--record-block") == 0 && i + 1 < argc)
            out.record_block_path = argv[++i];
        else if (std::strcmp(argv[i], "--study") == 0 && i + 1 < argc)
            out.study_path = argv[++i];
        else if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            out.out_path = argv[++i];
        else if (std::strcmp(argv[i], "--name") == 0 && i + 1 < argc)
            out.name_filter = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (std::strcmp(argv[i], "--web") == 0 && i + 1 < argc)
            out.web_port = static_cast<uint16_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (std::strcmp(argv[i], "--web-root") == 0 && i + 1 < argc)
            out.web_root = argv[++i];
        else if (std::strcmp(argv[i], "--ops-conf") == 0 && i + 1 < argc)
            out.ops_conf = argv[++i];
        else if (std::strcmp(argv[i], "--web-bind") == 0 && i + 1 < argc)
            out.web_bind = argv[++i];
        else
            out.conf_path = argv[i];
    }
}

void print_usage() noexcept {
    std::fprintf(stderr,
                 "usage: cd pitlane-trading && ../build/pitlane_trading [--full|--serve|--bench-hot|--backtest|--research] "
                 "[--tape FILE] [--record FILE] [--record-block FILE] [--study FILE] [--out FILE] [--name N] "
                 "[--md-export DIR|FILE] "
                 "[--web PORT] [--web-bind ADDR] [--web-root DIR] [--ops-conf FILE] conf.conf\n"
                 "       multi-process live: --mp [--restart] [--reset-desk] [--web PORT] conf.conf\n"
                 "       one role: --role md|engine|td|strat|collector|collector-host [--cluster FILE] conf.conf\n"
                 "       collector: [--gw-id ID] [--adapter-conf FILE]  collector-host: local process agent\n"
                 "live confs name adapter = <name>; its settings load from conf/adapters/<name>.conf "
                 "(or adapter_conf = FILE)\n");
}

}  // namespace trading_app
