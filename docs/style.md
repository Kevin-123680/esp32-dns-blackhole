# 代码风格

口径：古典 C89，K&R，极简直接。目标是让 600 行固件一眼能读完、能手工推演。

## 适用范围

- `src/*.c`、`include/*.h`：按下面规则
- `src/main.cpp`：Arduino 入口胶水，C++ 语法最小化，只写 `setup/loop` 和硬件适配；不把 DNS 逻辑放进来
- `tools/*.py`：不强制 PEP8，保持短小直接
- `verify/*.c`：测试代码可放宽（允许 C99 写法、`_POSIX_C_SOURCE`）

## 硬标准

1. **C89 风格**：变量在块首声明；注释只用 `/* ... */`；不用变长数组；不在语句后声明变量
2. **K&R 排版**：函数左花括号独占一行；控制语句左花括号同行；`if (x) {` / `} else {`
3. **Tab 缩进**，不用空格对齐
4. **短命名**：`i, n, p, q, lq, lr, uid, cid` 优先；全局 `g_` 前缀；内部函数 `static`；宏全大写
5. **头文件**：include guard；对外接口一律 `extern "C"` 包裹；只放声明，不放实现
6. **内存**：长期运行路径（`dns_task`、`loop`）不 `malloc`；静态表 + 固定上限；任何 `memcpy` / `strncpy` 前先做边界检查
7. **错误处理**：返回 `int`（0 / -1 或条数）；不用异常；日志走 `ESP_LOGI/W/E`（固件 `.c` 文件 include `esp32-hal-log.h`，不要直接 include `esp_log.h`，否则被 `CONFIG_LOG_MAXIMUM_LEVEL=1` 编掉）或 `Serial.printf`（main.cpp）
8. **注释**：中文；解释“为什么”，不复述代码；关键安全边界写清楚（例如缓冲区越界检查）
9. **不用过度抽象**：不引入函数指针表、不拆层、不为 1 个调用点建结构体；需要就写 `static` 函数

## 示例

```c
static int suf_match(const char *q, int lq, const char *r, int lr)
{
	int i;

	if (lr > lq)
		return 0;
	for (i = 1; i <= lr; i++)
		if (q[lq - i] != r[lr - i])
			return 0;
	if (lr == lq)
		return 1;
	return q[lq - lr - 1] == '.';
}
```

## 提交前自检

- [ ] `pio run` 零 warning
- [ ] 宿主机 `test_rules` / `test_dns` 输出 `ALL OK`
- [ ] 新数组/缓冲算过 RAM；`TASK_STACK` 是否够
- [ ] 新增对外函数都在 `extern "C"` 里
- [ ] 缓冲区读写都检查了长度
- [ ] 新参数进了 `config.h` 并在 `docs/architecture.md` 参数表登记
- [ ] README / docs 同步