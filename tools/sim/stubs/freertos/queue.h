#pragma once
#include "FreeRTOS.h"
QueueHandle_t xQueueCreate(uint32_t len, uint32_t item);
BaseType_t xQueueReceive(QueueHandle_t q, void *out, TickType_t wait);
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
