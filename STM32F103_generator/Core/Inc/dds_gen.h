#ifndef DDS_GEN_H
#define DDS_GEN_H

#include "main.h"

void DDS_Init(TIM_HandleTypeDef *htim_pwm, TIM_HandleTypeDef *htim_dds);
void DDS_Task_Button(void);
void DDS_Timer_Callback(TIM_HandleTypeDef *htim);

#endif // DDS_GEN_H