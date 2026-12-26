#include "judahModBus.h"

// run once at beginning of program, 
modbus_t *setupContext(const char *port, int baud) {
    // create new context with port, parity, and bit amount
    modbus_t *ctx = modbus_new_rtu(port, baud, 'N', 8, 1);

    // if context is not created properlly then print error and return NULL
    if (ctx == NULL) {
        fprintf(stderr, "Unable to create libmodbus context\n");
        return NULL;
    }

    // if no RS485 connection then print error and return NULL
    if (modbus_connect(ctx) == -1) {
        fprintf(stderr, "Connection failed: %s\n", modbus_strerror(errno));
        modbus_free(ctx);
        return NULL;
    }

    // return new context if all is sucessful 
    return ctx;
}

// add a slave to the slave list
struct slave *addSlave(struct slave *slaveList, int slaveAmount, int newID, float timeForData, char *slaveName) {
    // increase size of slave list to fit new slave and print error if allocation fails
    struct slave *tempList = realloc(slaveList, (slaveAmount + 1) * sizeof(struct slave));
    if (tempList == NULL) {
        fprintf(stderr, "Failed to allocate memory for slave list\n");
        return slaveList;
    }

    // make slave list point to new list now that allocation is sucessful
    slaveList = tempList;

    // propogate new slave info
    slaveList[slaveAmount].slaveID = newID;
    strcpy(slaveList[slaveAmount].name, slaveName);
    slaveList[slaveAmount].timeInterval = timeForData;
    for (int i = 0; i < 6; i++) {
        slaveList[slaveAmount].slaveRegister[i] = -1; // stores as 65535
    }

    // return slave list
    return slaveList;
}

// read data from a slave
struct slave readSlave(modbus_t *ctx, struct slave s) {
    // specify which slave data is being read from
    modbus_set_slave(ctx, s.slaveID);

    // save data to slaveRegister in struct slave
    // rc is the number of registers in which data was stored
    int rc = modbus_read_input_registers(ctx, 0, 6, s.slaveRegister);

    // return -1 if data isn't read properlly
    if (rc == -1) {
        fprintf(stderr, "Failed to read slave %d: %s\n", s.slaveID, modbus_strerror(errno));
        return s;
    }

    // return 0 if data read properlly
    return s;
}

// Read 6 input registers from a slave and fill s->slaveRegister.
// Returns 0 on success, or -1 if the context/slave is invalid or the read fails.
int readSlaveStatus(modbus_t *ctx, struct slave *s) {
    // Guard against null pointers before calling libmodbus
    if (!ctx || !s) return -1;

    // Target the requested slave ID on the RS485 bus
    modbus_set_slave(ctx, s->slaveID);

    // Read 6 consecutive input registers starting at address 0 into s->slaveRegister
    int rc = modbus_read_input_registers(ctx, 0, 6, s->slaveRegister);

    // Return -1 if libmodbus reported a timeout or communication error
    if (rc == -1) {
        fprintf(stderr, "Failed to read slave %d: %s\n", s->slaveID, modbus_strerror(errno));
        return -1;
    }

    // Success: s->slaveRegister[0..5] now holds the latest readings
    return 0;
}