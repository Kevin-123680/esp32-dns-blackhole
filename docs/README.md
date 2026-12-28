# 文档导航

[中文](README.md) | [English (AI translated)](README_EN.md)

ESP32-WROOM-32 局域网 DNS 广告黑洞。监听 UDP:53，只收同网段来源；规则为 Flash mmap 40-bit 哈希 + 精确放行表，命中回 `0.0.0.0` / `::` / 空 NOERROR，其余转发上游；A 记录做本地缓存；上游超时回 `SERVFAIL`；串口 NVS 配网。

## 一页纸数据流

```
客户端 --udp:53--> [g_sock] dns_task (core1, prio 6, select 100ms)
                       |
                       +-- rules_match  命中 --> 0.0.0.0 / :: / 空 NOERROR
                       +-- A 且缓存命中   --> 本地应答，TTL 取剩余
                       +-- 未命中 --> fwd(): ID 改槽位号 -> [g_up] --> 223.5.5.5 / 119.29.29.29
                                                         |
              on_up(): 校验来源，还原 ID，回客户端 <-- 上游回包
                       顺手 take_a() 缓存第一条 A
                       超时 800ms -> SERVFAIL；连续 3 次 -> 切上游
```

## 文档清单

| 文档 | 内容 | 什么时候看 |
|---|---|---|
| [architecture.md](architecture.md) | 分层、任务模型、启动流程、查询状态机、内存预算、参数取舍 | 改行为、加功能前 |
| [modules.md](modules.md) | 文件职责、对外接口、内部函数、规则二进制格式、DNS 报文口径 | 调函数、改格式 |
| [testing.md](testing.md) | 宿主机回归、bench、真机验收、串口调试 | 改完代码验证 |
| [test-report.md](test-report.md) | 真机测试记录（2026-12-18）：芯片、烧录、日志、兜底、哈希 mmap/白名单/NVS | 看实测结果 |
| [deployment.md](deployment.md) | 硬件、烧录、路由器、规则更新、日志字典、故障排查 | 上机、排障 |
| [style.md](style.md) | C89 子集、K&R、Tab、命名、头文件规则 | 写新代码 |
| [CHANGELOG.md](CHANGELOG.md) | 迭代记录 | 回溯改了什么 |

## 阅读路径

- 第一次接手：根目录 `README.md` → `architecture.md` → `deployment.md`
- 准备改代码：`modules.md` → `style.md` → `testing.md`
- 现场出问题：`deployment.md` 的故障排查表 → 串口发 `s` / `c` / `d`