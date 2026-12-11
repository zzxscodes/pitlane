# 主机静默配置清单

pitlane 的 `host/` 只修改**当前**进程或线程，不改动 GRUB、不停止 `irqbalance`、不创建 cpuset。上线前请先按本清单配置好操作系统，再视需要调用 `conf_apply_host`。

1. **核隔离** — 交易核使用 `isolcpus` / `nohz_full` / `rcu_nocbs`；IRQ 应避开这些核。
2. **中断** — 将网卡/存储 IRQ 绑定到非交易核（`irq_affinity_list_set`）；关闭或限制 `irqbalance`。
3. **大页** — 预留显式大页（`hugepage_count_ensure`）；关闭 THP（`thp_disable`）。库映射使用 hugetlbfs / `MAP_HUGETLB`，不使用 THP。
4. **锁页** — 提高 `RLIMIT_MEMLOCK`，再调用 `mem_lock_all` 或按映射使用 `MapOpt::lock`。
5. **NUMA** — 将进程与映射绑定到同一节点。
6. **实时** — `SCHED_FIFO`/`RR` 需要相应权限；应与亲和性配合使用。
7. **频率** — 使用 performance 调速器；避免仅依赖 AVX-512 的代码路径（`PITLANE_NATIVE` 下自动向量宽度上限为 256 位）。

这些设置位于进程之外；`conf_apply_host` 只处理调用进程自身能够修改的部分。

当前验证所用的 Docker 容器为非特权环境（`CapEff=0`、`RLIMIT_MEMLOCK` 64 KiB、显式大页池为 0、THP 为 `madvise`、调频为 `powersave`、无 `isolcpus`/`nohz_full`/`rcu_nocbs`），上述主机项无法在容器内启用；`conf_apply_host` 对大页、THP、锁页与实时调度的尝试只会返回失败提示（核隔离、IRQ 与调频需宿主机配置），desk 映射回退普通页。文档中的性能数字因此是共享容器下的保守值。