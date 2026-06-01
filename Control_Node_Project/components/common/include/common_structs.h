#ifndef COMMON_STRUCTS_H
#define COMMON_STRUCTS_H

typedef struct {
    float temperature;
    float humidity;
    int co2;
    int pir; // Not displayed
} sensor_data_t;

#endif // COMMON_STRUCTS_H
