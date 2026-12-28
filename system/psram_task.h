#pragma once

#include <esp_cpu.h>
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <sdkconfig.h>

// Tasks with their stack in PSRAM, for those that wait most of the time: internal RAM is what every firmware runs
// out of first. The HAL's own (the link's; the system menu's with CONFIG_CARDENZA_HAL_SYSTEM_MENU_PSRAM_STACK) and
// a firmware's.
namespace CardenzaHAL::System {

    // The task's stack in PSRAM where the build allows it (CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY) and there is
    // some, in internal RAM otherwise; its control block is always internal. Such a task
    // - never touches the flash itself (NVS, partitions, the boot slot, mapping a part of it): ESP-IDF stops with an
    //   assert, the cache its stack is read through being off. OnInternalStack is for that (Settings::Flush needs
    //   none: its own task writes);
    // - never enters deep sleep itself (OnInternalStack again);
    // - never ends by itself: another task ends it, with vTaskDeleteWithCaps.
    // A restart is fine from it (esp_restart moves to internal RAM first).
    inline BaseType_t StartTaskInPsram(TaskFunction_t run, const char* name, uint32_t stackBytes, void* argument, UBaseType_t priority,
                                       TaskHandle_t* task, BaseType_t core)
    {
#if CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY
        if (xTaskCreatePinnedToCoreWithCaps(run, name, stackBytes, argument, priority, task, core, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS)
            return pdPASS;
#endif
        return xTaskCreatePinnedToCoreWithCaps(run, name, stackBytes, argument, priority, task, core, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }

    // Runs `work` with a stack in internal RAM and comes back when it is done: here when this task has one, on a
    // short task of `stackBytes` otherwise. False: there was no room for that task, and `work` did not run.
    inline bool OnInternalStack(void (*work)(void*), void* argument, uint32_t stackBytes)
    {
        if (!esp_ptr_external_ram(esp_cpu_get_sp()))
        {
            work(argument);
            return true;
        }
        struct Call {
            void (*work)(void*);
            void* argument;
            TaskHandle_t caller;
        } call{work, argument, xTaskGetCurrentTaskHandle()};
        const auto run = [](void* context) {
            const Call& call = *static_cast<Call*>(context);
            call.work(call.argument);
            xTaskNotifyGiveIndexed(call.caller, 0);
            vTaskDelete(nullptr);
        };
        // On the caller's core: an interrupt the work allocates stays where the caller would have had it.
        if (xTaskCreatePinnedToCore(run, "sys_internal", stackBytes, &call, uxTaskPriorityGet(nullptr), nullptr, xTaskGetCoreID(nullptr)) != pdPASS)
            return false;
        while (ulTaskNotifyTake(pdTRUE, portMAX_DELAY) == 0) {}
        return true;
    }

}  // namespace CardenzaHAL::System
