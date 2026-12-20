#ifndef INA219_H
#define INA219_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool ina219_i2c_init(void);
bool ina219_detect(void);

float ina219_read_bus_voltage_V(void);
float ina219_read_shunt_voltage_mV(void);
float ina219_read_current_mA(void);
float ina219_read_power_mW(void);

#ifdef __cplusplus
}
#endif

#endif