#ifndef JUDAHMODBUS_H
#define JUDAHMODBUS_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

// libmodbus
#include <modbus.h>

struct slave {
    int slaveID;
    uint16_t slaveRegister[6];
};

// run once at beginning of program, 
modbus_t *setupContext(const char *port, int baud);

// add a slave to the slave list
struct slave *addSlave(struct slave *slaveList, int slaveAmount, int newID);

// read data from a slave
struct slave readSlave(modbus_t *ctx, struct slave s);

#endif