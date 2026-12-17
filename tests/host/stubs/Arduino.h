#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

extern "C" {
unsigned long millis();
unsigned long micros();
void delay(uint32_t ms);
void NVIC_SystemReset();
void enterSerialDfu();
void enterUf2Dfu();
uint32_t __get_PRIMASK();
void __disable_irq();
void __set_PRIMASK(uint32_t mask);
}

// Collects what the firmware prints in host::serialOut.
class HostSerial {
    public:
	int availableForWrite();
	size_t printf(const char *format, ...)
		__attribute__((format(printf, 2, 3)));
	size_t println(const char *str = "");
};

extern HostSerial Serial;

// The nRF52 core's Arduino.h brings in FreeRTOS.
typedef unsigned long UBaseType_t;
typedef void *TaskHandle_t;
enum { TASK_PRIO_LOW = 1, TASK_PRIO_HIGH = 3 };
UBaseType_t uxTaskPriorityGet(TaskHandle_t task);
void vTaskPrioritySet(TaskHandle_t task, UBaseType_t priority);

struct NRF_POWER_Type {
	volatile uint32_t USBREGSTATUS;
};
extern NRF_POWER_Type hostPower;
#define NRF_POWER (&hostPower)
#define POWER_USBREGSTATUS_VBUSDETECT_Msk 1u
