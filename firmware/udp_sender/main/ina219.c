#include "ina219.h"

#include <stdio.h>
#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define INA219_I2C_PORT        I2C_NUM_0
#define INA219_SDA_GPIO        21
#define INA219_SCL_GPIO        22
#define INA219_I2C_FREQ_HZ     100000
#define INA219_I2C_ADDRESS     0x40

#define INA219_REG_CONFIG      0x00
#define INA219_REG_SHUNT_V     0x01
#define INA219_REG_BUS_V       0x02

/*
 * Most common INA219 breakout boards use a 0.1 ohm shunt resistor.
 * If your board says R100 on the shunt resistor, this is 0.1 ohm.
 */
#define INA219_SHUNT_OHMS      0.1f

static i2c_master_bus_handle_t bus_handle = NULL;
static i2c_master_dev_handle_t ina219_handle = NULL;

static bool ina219_read_register(uint8_t reg, uint16_t *value)
{
    if (ina219_handle == NULL || value == NULL) {
        return false;
    }

    uint8_t data[2] = {0};

    esp_err_t err = i2c_master_transmit_receive(
        ina219_handle,
        &reg,
        1,
        data,
        2,
        pdMS_TO_TICKS(1000)
    );

    if (err != ESP_OK) {
        printf("INA219 register read failed. reg=0x%02X err=%s\n",
               reg,
               esp_err_to_name(err));
        return false;
    }

    *value = ((uint16_t)data[0] << 8) | data[1];
    return true;
}

bool ina219_i2c_init(void)
{
    i2c_master_bus_config_t bus_config = {
        .i2c_port = INA219_I2C_PORT,
        .sda_io_num = INA219_SDA_GPIO,
        .scl_io_num = INA219_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };

    esp_err_t err = i2c_new_master_bus(&bus_config, &bus_handle);

    if (err != ESP_OK) {
        printf("I2C bus init failed: %s\n", esp_err_to_name(err));
        return false;
    }

    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = INA219_I2C_ADDRESS,
        .scl_speed_hz = INA219_I2C_FREQ_HZ,
    };

    err = i2c_master_bus_add_device(bus_handle, &dev_config, &ina219_handle);

    if (err != ESP_OK) {
        printf("INA219 device add failed: %s\n", esp_err_to_name(err));
        return false;
    }

    printf("I2C initialised: SDA=GPIO%d, SCL=GPIO%d, address=0x%02X\n",
           INA219_SDA_GPIO,
           INA219_SCL_GPIO,
           INA219_I2C_ADDRESS);

    return true;
}

bool ina219_detect(void)
{
    uint16_t config_value = 0;

    if (!ina219_read_register(INA219_REG_CONFIG, &config_value)) {
        printf("INA219 not found at address 0x%02X\n", INA219_I2C_ADDRESS);
        return false;
    }

    printf("INA219 found at address 0x%02X\n", INA219_I2C_ADDRESS);
    printf("INA219 config register 0x00 = 0x%04X\n", config_value);

    return true;
}

float ina219_read_bus_voltage_V(void)
{
    uint16_t raw = 0;

    if (!ina219_read_register(INA219_REG_BUS_V, &raw)) {
        return -1.0f;
    }

    /*
     * Bus voltage register:
     * Bits [15:3] contain bus voltage.
     * LSB = 4 mV.
     */
    uint16_t bus_raw = raw >> 3;
    float voltage_V = bus_raw * 0.004f;

    return voltage_V;
}

float ina219_read_shunt_voltage_mV(void)
{
    uint16_t raw_u16 = 0;

    if (!ina219_read_register(INA219_REG_SHUNT_V, &raw_u16)) {
        return 0.0f;
    }

    /*
     * Shunt voltage register is signed.
     * LSB = 10 uV = 0.01 mV.
     */
    int16_t raw_i16 = (int16_t)raw_u16;
    float shunt_mV = raw_i16 * 0.01f;

    return shunt_mV;
}

float ina219_read_current_mA(void)
{
    /*
     * Current is derived directly from shunt voltage:
     *
     * I = V / R
     *
     * shunt_mV / 1000 = shunt volts
     * current_A = shunt_V / shunt_ohms
     * current_mA = current_A * 1000
     *
     * With 0.1 ohm shunt and 10 uV LSB:
     * 1 raw count = 0.1 mA.
     */
    float shunt_mV = ina219_read_shunt_voltage_mV();
    float current_mA = shunt_mV / INA219_SHUNT_OHMS;

    return current_mA;
}

float ina219_read_power_mW(void)
{
    float voltage_V = ina219_read_bus_voltage_V();
    float current_mA = ina219_read_current_mA();

    if (voltage_V < 0.0f) {
        return -1.0f;
    }

    return voltage_V * current_mA;
}