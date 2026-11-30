#include "dsp_app.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "arm_math.h"
#include <stdio.h>
#include <string.h>

extern ADC_HandleTypeDef hadc1;
extern TIM_HandleTypeDef htim2;
extern UART_HandleTypeDef huart1;

#define BLOCK_SIZE      256
#define ADC_BUF_SIZE    (BLOCK_SIZE * 2)

// Буфер DMA
static uint16_t adc_buf[ADC_BUF_SIZE];

// Синхронизация DMA
static volatile uint32_t dma_seq_num = 0;
static volatile uint32_t dma_drop_cnt = 0;
static volatile uint8_t  filter_enabled = 1; // По умолчанию фильтр ВКЛ

// Коэффициенты IIR Butterworth HPF 2 порядка (Fs=3200 Гц, Fc=200 Гц)
static const float32_t hp_coeffs[5] = {
     0.75707638f,
    -1.51415275f,
     0.75707638f,
     1.45424359f,
    -0.57406192f
};
static float32_t hp_state[4] = {0.0f};
static arm_biquad_casd_df1_inst_f32 iir_inst;

// Окно Ханна и FFT
static float32_t hann_win[BLOCK_SIZE];
static float32_t win_sum = 0.0f;
static arm_rfft_fast_instance_f32 rfft_inst;

// Структура результатов для очереди
typedef struct {
    uint32_t amp50_raw;
    uint32_t amp800_raw;
    uint32_t amp50_proc;
    uint32_t amp800_proc;
    uint32_t dominant_bin;
    uint8_t  filter_on;
    uint32_t dma_drop;
} DspResult_t;

static TaskHandle_t xDspTaskHandle = NULL;
static QueueHandle_t xResultQueue = NULL;



// Функция расчёта спектра
static void Compute_Spectrum_Amps(const float32_t *sig, uint32_t *amp50, uint32_t *amp800, uint32_t *dom_bin)
{
    static float32_t windowed[BLOCK_SIZE];
    static float32_t fft_out[BLOCK_SIZE];
    static float32_t mag[BLOCK_SIZE / 2 - 1]; // 127 бинов (от 1 до 127)

    // Наложение окна Ханна
    // Умножаем сигнал на окно Ханна, чтобы сгладить края блока
    arm_mult_f32((float32_t *)sig, hann_win, windowed, BLOCK_SIZE);

    // Делаем БПФ, превращая волну во времени в набор частот
    arm_rfft_fast_f32(&rfft_inst, windowed, fft_out, 0);

    // Считаем длину вектора каждой частоты
    arm_cmplx_mag_f32(&fft_out[2], mag, (BLOCK_SIZE / 2) - 1);

    // Нормировка амплитуд и перевод в условные единицы * 1000
    // mag[3]  -> бин 4 (50 Гц),
    // mag[63] -> бин 64 (800 Гц)
    float32_t a50  = (2.0f * mag[3])  / win_sum;
    float32_t a800 = (2.0f * mag[63]) / win_sum;

    *amp50  = (uint32_t)(a50  * 1000.0f + 0.5f);
    *amp800 = (uint32_t)(a800 * 1000.0f + 0.5f);

    if (dom_bin != NULL) {
        float32_t max_val = 0.0f;
        uint32_t max_idx = 0;
        arm_max_f32(mag, (BLOCK_SIZE / 2) - 1, &max_val, &max_idx);
        *dom_bin = max_idx + 1; // +1, так как mag[0] соответствует 1-му бину
    }
}


// Задача высокой приоритетности: обработка ЦОС
static void Task_DSP(void *pvParameters)
{
    static uint16_t local_adc[BLOCK_SIZE];
    static float32_t sig_raw[BLOCK_SIZE];
    static float32_t sig_proc[BLOCK_SIZE];

    uint32_t notified_seq = 0;
    uint8_t prev_flt_state = filter_enabled;
    uint8_t skip_transient_block = 0;

    for (;;) {

        // Ожидаем уведомление от DMA ISR
        if (xTaskNotifyWait(0, 0xFFFFFFFF, &notified_seq, portMAX_DELAY) == pdTRUE) {
            
            // Нечётный номер -> первая половина (0..255), чётный -> вторая (256..511)
            uint16_t *src_ptr = (notified_seq & 1U) ? &adc_buf[0] : &adc_buf[BLOCK_SIZE];

            // Копируем данные в локальный буфер
            memcpy(local_adc, src_ptr, BLOCK_SIZE * sizeof(uint16_t));

            // Проверка не перезаписал ли DMA буфер во время копирования
            if (dma_seq_num != notified_seq) {
                dma_drop_cnt++;
                continue;
            }

            // Проверка переключения фильтра
            // Если пользователь только что нажал кнопку включения/выключения фильтра,
            // то мы обнуляем память фильтра hp_state и пропускаем 1 переходный блок, чтобы на графике не было скачка
            uint8_t curr_flt = filter_enabled;
            if (curr_flt != prev_flt_state) {

                memset(hp_state, 0, sizeof(hp_state));
                arm_biquad_cascade_df1_init_f32(&iir_inst, 1, hp_coeffs, hp_state);
                skip_transient_block = 1;
                prev_flt_state = curr_flt;
            }


            // 1. Расчёт среднего из полученных значений АЦП
            uint32_t sum = 0;
            for (uint32_t i = 0; i < BLOCK_SIZE; i++) {
                sum += local_adc[i];
            }
            float32_t mean = (float32_t)sum / (float32_t)BLOCK_SIZE;


            // 2. Удаление постоянного смещения 1.65 В и нормировка
            // После этого значения колеблются вокруг 0.0 в диапазоне от -1.0 до +1.0
            for (uint32_t i = 0; i < BLOCK_SIZE; i++) {
                sig_raw[i] = ((float32_t)local_adc[i] - mean) / 2048.0f;    // 2048 это середина у АЦП 12 бит (2^12 = 4096)
            }


            // 3. IIR фильтрация
            if (curr_flt) {
                 // Если фильтр включен, пропускаем сигнал sig_raw через IIR-фильтр
                 //  и получаем очищенный сигнал sig_proc (где 50 Гц ослаблена в несколько раз, а 800 Гц осталась целой)
                arm_biquad_cascade_df1_f32(&iir_inst, sig_raw, sig_proc, BLOCK_SIZE);
            } else {
                // Если фильтр выключен просто копируем sig_raw в sig_proc без изменений
                memcpy(sig_proc, sig_raw, BLOCK_SIZE * sizeof(float32_t));
            }

            // Пропускаем первый переходный блок после смены состояния фильтра
            if (skip_transient_block) {
                skip_transient_block = 0;
                continue;
            }


            // 4. Спектральный анализ
            // Считаем спектр дважды: для сырого сигнала (sig_raw) и для отфильтрованного (sig_proc),
            // чтобы на графике можно было сравнить До и После.
            DspResult_t res;
            Compute_Spectrum_Amps(sig_raw,  &res.amp50_raw,  &res.amp800_raw,  NULL);
            Compute_Spectrum_Amps(sig_proc, &res.amp50_proc, &res.amp800_proc, &res.dominant_bin);

            res.filter_on = curr_flt;
            res.dma_drop  = dma_drop_cnt;

            // Отправляем актуальный результат в очередь длиной 1
            xQueueOverwrite(xResultQueue, &res);
        }
    }
}



// Задача нормального приоритета: опрос кнопки и отправка телеметрии
static void Task_Telemetry(void *pvParameters)
{
    DspResult_t res = {0};
    char tx_buf[192];
    uint8_t btn_prev = 1;
    uint32_t tick_acc = 0;

    for (;;) {
        // Опрос кнопки каждые 20 мс
        uint8_t btn_curr = HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_0);
        if (btn_prev == 1 && btn_curr == 0) {
            vTaskDelay(pdMS_TO_TICKS(30)); // Антидребезг
            if (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_0) == 0) {
                filter_enabled = !filter_enabled;
                HAL_GPIO_WritePin(GPIOC, GPIO_PIN_13, filter_enabled ? GPIO_PIN_RESET : GPIO_PIN_SET);
            }
        }
        btn_prev = btn_curr;

        // Передача телеметрии каждые ~160 мс (8 циклов по 20 мс)
        tick_acc += 20;
        if (tick_acc >= 160) {
            tick_acc = 0;
            if (xQueuePeek(xResultQueue, &res, 0) == pdTRUE) {
                int len = snprintf(tx_buf, sizeof(tx_buf),
                    ">amp50_raw:%lu\n"
                    ">amp800_raw:%lu\n"
                    ">amp50_proc:%lu\n"
                    ">amp800_proc:%lu\n"
                    ">dominant_bin:%lu\n"
                    ">filter_on:%u\n"
                    ">dma_drop:%lu\n",
                    res.amp50_raw,
                    res.amp800_raw,
                    res.amp50_proc,
                    res.amp800_proc,
                    res.dominant_bin,
                    res.filter_on,
                    res.dma_drop
                );
                if (len > 0) {
                    HAL_UART_Transmit(&huart1, (uint8_t *)tx_buf, (uint16_t)len, 50);
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}


// Инициализация приемника. 
void DSP_App_Init(void)
{
    // 1. Предрасчёт окна Ханна и его суммы
    win_sum = 0.0f;

    // Заполняем массив колоколообразной кривой (по краям 0, в центре 1)
    for (uint32_t i = 0; i < BLOCK_SIZE; i++) {
        hann_win[i] = 0.5f * (1.0f - arm_cos_f32((2.0f * PI * (float32_t)i) / (float32_t)(BLOCK_SIZE - 1)));
        win_sum += hann_win[i];
    }

    // 2. Инициализация IIR и БПФ
    // hp_coeffs - заранее рассчитаные коэфициенты для фильтра
    arm_biquad_cascade_df1_init_f32(&iir_inst, 1, hp_coeffs, hp_state);

    // Готовим структуру быстрого преобразования Фурье на 256 точек
    arm_rfft_fast_init_f32(&rfft_inst, BLOCK_SIZE);

    // 3. Индикатор, показывающий что фильтр вулючен
    HAL_GPIO_WritePin(GPIOC, GPIO_PIN_13, filter_enabled ? GPIO_PIN_RESET : GPIO_PIN_SET);

    // 4. Создание очереди и 2 задачи FreeRTOS
    xResultQueue = xQueueCreate(1, sizeof(DspResult_t));

    xTaskCreate(Task_DSP,       "DSP",       1024, NULL, tskIDLE_PRIORITY + 3, &xDspTaskHandle);
    xTaskCreate(Task_Telemetry, "Telemetry", 512,  NULL, tskIDLE_PRIORITY + 1, NULL);

    // 5. Запуск ADC с DMA и таймера-триггера
    HAL_ADC_Start_DMA(&hadc1, (uint32_t *)adc_buf, ADC_BUF_SIZE);
    HAL_TIM_Base_Start(&htim2);
}


// Колбэк DMA - первая половина буфера заполнена (вызываются из прерывания)
void HAL_ADC_ConvHalfCpltCallback(ADC_HandleTypeDef *hadc)
{
    if (hadc->Instance == ADC1 && xDspTaskHandle != NULL) {
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        dma_seq_num++;                                                                                      // Увеличиваем номер блока на единицу
        xTaskNotifyFromISR(xDspTaskHandle, dma_seq_num, eSetValueWithOverwrite, &xHigherPriorityTaskWoken); // Передаём dma_seq_num в задачу Task_DSP
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
    }
}

// Колбэк DMA - вторая половина буфера заполнена(вызываются из прерывания)
void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *hadc)
{
    if (hadc->Instance == ADC1 && xDspTaskHandle != NULL) {
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        dma_seq_num++;
        xTaskNotifyFromISR(xDspTaskHandle, dma_seq_num, eSetValueWithOverwrite, &xHigherPriorityTaskWoken);
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
    }
}