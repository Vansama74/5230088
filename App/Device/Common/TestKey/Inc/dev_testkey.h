/**
 * @file    dev_testkey.h
 * @brief   三个测试键框架占位（未实现：不注册 initcall、不读引脚）
 *
 * 契约（改错静默致现场故障）：① 当前仅框架，dev_testkey_init() 为空桩；
 * ② 按键低有效，硬件 10k 上拉 + 100nF，软件去抖 10~20ms；③ 按网络名对脚：
 * TESTKEY1=PE6、TESTKEY2=PB9、TESTKEY3=PB8（与丝印 TEST3/TEST2/TEST1 反序）。
 * 详见 docs/02_HAL_BSP接口设计.md §3.4、docs/00_主控板硬件详情.md §8
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief  测试键初始化占位。
 * @note   当前为空桩，不注册 initcall；实现时按 docs/02 §3.4 补去抖与事件接口。
 */
void dev_testkey_init(void);

#ifdef __cplusplus
}
#endif
