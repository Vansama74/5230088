/**
 * @file    app_main.cpp
 * @brief   App 入口：只调 app::Startup
 *
 */

#include "app_startup.h"

int main(void)
{
    app::Startup::instance().run();

    /* 调度器不返回；防御性占位 */
    for (;;)
    {
    }
}
