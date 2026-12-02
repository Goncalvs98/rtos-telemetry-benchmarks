#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "esp_cpu.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "spsc_ring.h"

#define BENCH_SAMPLES       4096U
#define BENCH_WARMUP        64U
#define IDEAL_1KHZ_CYCLES   240000U /* 1 ms @ 240 MHz */
#define PROBE_GPIO          GPIO_NUM_26

static uint32_t g_samples[BENCH_SAMPLES];
static volatile bool g_stress_active = false;
static TaskHandle_t g_jitter_task_handle = NULL;

/* =========================================================================
 * Carga sintetica no Core 0 (simula contencao de rede/CPU)
 * ========================================================================= */
static void core0_stress_task(void *arg) {
    (void)arg;
    volatile uint32_t acc = 0;
    while (g_stress_active) {
        for (uint32_t i = 0; i < 4000U; ++i) {
            acc ^= (i * 2654435761U);
        }
        taskYIELD();
    }
    vTaskDelete(NULL);
}

/* =========================================================================
 * Calibracao de overhead do registrador CCOUNT
 * ========================================================================= */
static uint32_t calibrate_ccount_overhead(void) {
    uint32_t min_delta = UINT32_MAX;
    for (uint32_t i = 0; i < 256U; ++i) {
        uint32_t t0 = esp_cpu_get_cycle_count();
        uint32_t t1 = esp_cpu_get_cycle_count();
        uint32_t d = t1 - t0;
        if (d < min_delta) {
            min_delta = d;
        }
    }
    return min_delta;
}

/* =========================================================================
 * Benchmark 1A: Jitter Otimizado (Core 1 isolado + GPTimer ISR)
 * ========================================================================= */
static bool IRAM_ATTR jitter_timer_cb(gptimer_handle_t timer,
                                      const gptimer_alarm_event_data_t *edata,
                                      void *user_ctx) {
    (void)timer;
    (void)edata;
    (void)user_ctx;
    BaseType_t woken = pdFALSE;
    if (g_jitter_task_handle != NULL) {
        vTaskNotifyGiveFromISR(g_jitter_task_handle, &woken);
    }
    return (woken == pdTRUE);
}

static void jitter_opt_task(void *arg) {
    TaskHandle_t caller = (TaskHandle_t)arg;
    g_jitter_task_handle = xTaskGetCurrentTaskHandle();

    gptimer_handle_t timer = NULL;
    gptimer_config_t tcfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000U, /* 1 us */
    };
    ESP_ERROR_CHECK(gptimer_new_timer(&tcfg, &timer));

    gptimer_event_callbacks_t cbs = {
        .on_alarm = jitter_timer_cb,
    };
    ESP_ERROR_CHECK(gptimer_register_event_callbacks(timer, &cbs, NULL));

    gptimer_alarm_config_t acfg = {
        .alarm_count = 1000U, /* 1 kHz */
        .reload_count = 0U,
        .flags.auto_reload_on_alarm = true,
    };
    ESP_ERROR_CHECK(gptimer_set_alarm_action(timer, &acfg));
    ESP_ERROR_CHECK(gptimer_enable(timer));
    ESP_ERROR_CHECK(gptimer_start(timer));

    uint32_t prev = 0;
    int level = 0;
    for (uint32_t i = 0; i < (BENCH_WARMUP + BENCH_SAMPLES); ++i) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint32_t now = esp_cpu_get_cycle_count();
        level ^= 1;
        gpio_set_level(PROBE_GPIO, level);

        if (i >= BENCH_WARMUP) {
            g_samples[i - BENCH_WARMUP] = now - prev;
        }
        prev = now;
    }

    ESP_ERROR_CHECK(gptimer_stop(timer));
    ESP_ERROR_CHECK(gptimer_disable(timer));
    ESP_ERROR_CHECK(gptimer_del_timer(timer));
    g_jitter_task_handle = NULL;

    xTaskNotifyGive(caller);
    vTaskDelete(NULL);
}

/* =========================================================================
 * Benchmark 1B: Jitter Baseline (Sem afinidade + vTaskDelayUntil)
 * ========================================================================= */
static void jitter_base_task(void *arg) {
    TaskHandle_t caller = (TaskHandle_t)arg;
    TickType_t last_wake = xTaskGetTickCount();
    uint32_t prev = esp_cpu_get_cycle_count();

    for (uint32_t i = 0; i < (BENCH_WARMUP + BENCH_SAMPLES); ++i) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(1));
        uint32_t now = esp_cpu_get_cycle_count();
        if (i >= BENCH_WARMUP) {
            g_samples[i - BENCH_WARMUP] = now - prev;
        }
        prev = now;
    }

    xTaskNotifyGive(caller);
    vTaskDelete(NULL);
}

/* =========================================================================
 * Benchmark 2A: IPC Otimizado (SPSC Lock-Free ping-pong Core 1 <-> Core 0)
 * ========================================================================= */
static spsc_ring_t g_ring_req;
static spsc_ring_t g_ring_rsp;
static volatile bool g_spsc_done = false;

static void spsc_echo_core0(void *arg) {
    (void)arg;
    uint32_t val = 0;
    while (!g_spsc_done) {
        if (spsc_pop(&g_ring_req, &val)) {
            while (!spsc_push(&g_ring_rsp, val)) {
            }
        }
    }
    vTaskDelete(NULL);
}

static void ipc_spsc_core1(void *arg) {
    TaskHandle_t caller = (TaskHandle_t)arg;
    uint32_t val = 0;

    for (uint32_t i = 0; i < (BENCH_WARMUP + BENCH_SAMPLES); ++i) {
        uint32_t t0 = esp_cpu_get_cycle_count();
        while (!spsc_push(&g_ring_req, i)) {
        }
        while (!spsc_pop(&g_ring_rsp, &val)) {
        }
        uint32_t t1 = esp_cpu_get_cycle_count();

        if (i >= BENCH_WARMUP) {
            g_samples[i - BENCH_WARMUP] = t1 - t0;
        }
    }

    g_spsc_done = true;
    xTaskNotifyGive(caller);
    vTaskDelete(NULL);
}

/* =========================================================================
 * Benchmark 2B: IPC Baseline (FreeRTOS xQueue ping-pong Core 1 <-> Core 0)
 * ========================================================================= */
static QueueHandle_t g_q_req = NULL;
static QueueHandle_t g_q_rsp = NULL;

static void xqueue_echo_core0(void *arg) {
    (void)arg;
    uint32_t val = 0;
    for (uint32_t i = 0; i < (BENCH_WARMUP + BENCH_SAMPLES); ++i) {
        xQueueReceive(g_q_req, &val, portMAX_DELAY);
        xQueueSend(g_q_rsp, &val, portMAX_DELAY);
    }
    vTaskDelete(NULL);
}

static void ipc_xqueue_core1(void *arg) {
    TaskHandle_t caller = (TaskHandle_t)arg;
    uint32_t val = 0;

    for (uint32_t i = 0; i < (BENCH_WARMUP + BENCH_SAMPLES); ++i) {
        uint32_t t0 = esp_cpu_get_cycle_count();
        xQueueSend(g_q_req, &i, portMAX_DELAY);
        xQueueReceive(g_q_rsp, &val, portMAX_DELAY);
        uint32_t t1 = esp_cpu_get_cycle_count();

        if (i >= BENCH_WARMUP) {
            g_samples[i - BENCH_WARMUP] = t1 - t0;
        }
    }

    xTaskNotifyGive(caller);
    vTaskDelete(NULL);
}

/* =========================================================================
 * Emissao CSV pela UART0
 * ========================================================================= */
static void dump_csv(const char *mode, uint32_t overhead) {
    for (uint32_t i = 0; i < BENCH_SAMPLES; ++i) {
        printf("%s,%" PRIu32 ",%" PRIu32 ",%" PRIu32 "\n",
               mode, i, g_samples[i], overhead);
    }
    fflush(stdout);
}

void app_main(void) {
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << PROBE_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io_conf));

    uint32_t overhead = calibrate_ccount_overhead();
    TaskHandle_t main_task = xTaskGetCurrentTaskHandle();

    printf("BEGIN_BENCHMARK\n");
    printf("mode,sample_idx,raw_cycles,ccount_overhead\n");

    /* 1. Jitter Otimizado */
    g_stress_active = true;
    xTaskCreatePinnedToCore(core0_stress_task, "stress0", 2048, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(jitter_opt_task, "jit_opt", 4096, main_task, 20, NULL, 1);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    g_stress_active = false;
    vTaskDelay(pdMS_TO_TICKS(50));
    dump_csv("jitter_opt", overhead);

    /* 2. Jitter Baseline */
    g_stress_active = true;
    xTaskCreatePinnedToCore(core0_stress_task, "stress0", 2048, NULL, 5, NULL, 0);
    xTaskCreate(jitter_base_task, "jit_base", 4096, main_task, 5, NULL);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    g_stress_active = false;
    vTaskDelay(pdMS_TO_TICKS(50));
    dump_csv("jitter_base", overhead);

    /* 3. IPC SPSC Lock-Free */
    spsc_init(&g_ring_req);
    spsc_init(&g_ring_rsp);
    g_spsc_done = false;
    xTaskCreatePinnedToCore(spsc_echo_core0, "spsc_c0", 2048, NULL, 10, NULL, 0);
    xTaskCreatePinnedToCore(ipc_spsc_core1, "spsc_c1", 4096, main_task, 10, NULL, 1);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    vTaskDelay(pdMS_TO_TICKS(50));
    dump_csv("ipc_spsc", overhead);

    /* 4. IPC FreeRTOS xQueue */
    g_q_req = xQueueCreate(8, sizeof(uint32_t));
    g_q_rsp = xQueueCreate(8, sizeof(uint32_t));
    xTaskCreatePinnedToCore(xqueue_echo_core0, "xq_c0", 2048, NULL, 10, NULL, 0);
    xTaskCreatePinnedToCore(ipc_xqueue_core1, "xq_c1", 4096, main_task, 10, NULL, 1);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    vQueueDelete(g_q_req);
    vQueueDelete(g_q_rsp);
    dump_csv("ipc_xqueue", overhead);

    printf("END_BENCHMARK\n");
}