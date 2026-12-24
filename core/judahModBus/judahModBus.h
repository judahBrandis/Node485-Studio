#ifndef JUDAHMODBUS_H
#define JUDAHMODBUS_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

// libmodbus
#include <modbus.h>

#define MAX_SLAVE_NAME 100

struct slave {
    int slaveID;
    uint16_t slaveRegister[6];
    char name[MAX_SLAVE_NAME];
    float timeInterval; // how often data is collected (seconds)
};

// run once at beginning of program, 
modbus_t *setupContext(const char *port, int baud);

// add a slave to the slave list
struct slave *addSlave(struct slave *slaveList, int slaveAmount, int newID, float timeForData, char *slaveName);

// read data from a slave
struct slave readSlave(modbus_t *ctx, struct slave s);

// Read 6 holding registers into s->slaveRegister; returns 0 on success, -1 on error
int readSlaveStatus(modbus_t *ctx, struct slave *s);

#endif