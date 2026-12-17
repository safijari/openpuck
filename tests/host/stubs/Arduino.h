#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

extern "C" {
unsigned long millis();
unsigned long micros();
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
