# Node485-Studio
Desktop companion app for Node485 modules. Supports automatic device discovery, manual or scheduled data polling, live dashboard visualization, and CSV logging.

## Overview
Node485 Studio is an application designed for the <a href="https://github.com/judahBrandis/Node485" target="_blank" rel="noopener">Node485 module</a>. 
These modules measure temperature and both AC and DC voltage and current. Using a wired connection, the slaves (Node485 modules) send data to the master
(computer wiht Node485 Studio on it) whenever the master requests data. Not only does Node485 Studio request data, but it also automatically pairs with 
slaves and can be used to generate real time dashboards displaying the status' of each Node485 module connected to the system. 

## Current Features
- Desktop application
- Generates window 

## Planned Features
- Receive data from Node485 modules (In progress)
- Allow user to determine what slave IDs are in the system through UI
- Allow user to change how often each slave sends data
- Log data in CSV file
- Allow user to create a dashboard 
- Allow user to save a dashboard

## Libraries
The main libraries used are Raylib and libmodbus. Raylib is used for creating the window / UI, while libmodbus is
used for sending and receiving commands from the master computer side. The [libmodbus license](libmodbus-3.2.0/src/CLA.txt) can be found in the
libmodbus folder in this project. 

## Methods

<!-- ----------------------------------------------------------------------------------------------- -->
<!-- createButton() -->

<details>
<summary id="Node485-1"><strong>createButton()</strong></summary>

<blockquote>

### Description
Creates a given button that automatically adjusts width in accordance with height and text size. 
When a mouse hovers over the button or clicks it, the color changes accordingly no matter the button color.
The raylib library is required for using this function.

### Syntax
- `createButton (xPosition, yPosition, height, textColor, buttonColor, buttonText)`

### Parameters
- `xPosition`: `float` data type. Expected values: 0.0 - 1.0. This is the percentage of the screen's width
the button is placed on where 0 is the left side of the screen and 1 is the right.
- `yPosition`: `float` data type. Expected values: 0.0 - 1.0. This is the percentage of the screen's height
the button is placed on where 0 is the top of the screen and 1 is the bottom.
- `height`: `float` data type. Expected values: 0.0 - 1.0. This is the percentage of the screen's height 
that the button takes up. 0 is none, 1 is the same height as the screen.
- `textColor`: `Color` data type. The color of the text.
- `buttonColor`: `Color` data type. The color of the button's background (rectangle).
- `buttonText`: A pointer to `char` data type(s). The text that'll be in the button.

### Example
```c
#include "raylib.h"
#include "judahUI.h"

// setup window before adding a button

// this variable can be used for other things if the button is pressed
int isButtonPressed = 0;

// counter is used for this specific examnple
int counter = 0;

// only checks if the button is clicked if isButtonPressed is set to 0. Otherwise, just draw the button
if (isButtonPressed == 0) {
    isButtonPressed = createButton(0.2, 0.2, 0.1, BLACK, LIGHTGRAY, "my button");
    counter = 0;
} else 
    createButton(0.2, 0.2, 0.1, BLACK, LIGHTGRAY, "my button");

// once task is done, allow button to be clicked again
// in this example, once 100 frames have been drawn, the button may be pressed again
counter++;
if (counter >= 100)
    isButtonPressed = 0;
```

</blockquote>
    
</details>

<!-- ----------------------------------------------------------------------------------------------- -->
<!-- setupContext() -->

<details>
<summary id="Node485-2"><strong>setupContext()</strong></summary>

<blockquote>

### Description
Create a new variable for the ModBus communication and ensure connection to RS485. This function must be ran
once at the beginning of the program before ModBus can be used. Requires libmodbus. 

### Syntax
- `setupContext(port, baud);`

### Return Type
`modbus_t *` data type. If sucessful, then returns a pointer that points to the ModBus context. If unsucessful, returns NULL. 

### Parameters
- `port`: `char *` data type. Port in which RS485 to USB adapter is connected to. 
- `baud`: `int` data type. The baud rate of ModBus communication. In this project, 9600 is used. 

### Example
```c
#include "judahModBus.h"

int main (void) {
    // baud rate
    const int BAUD_RATE = 9600;
    
    // the port in which the RS485 to USB adapter connects
    const char *MODBUS_PORT = "\\\\.\\COM10";

    modbus_t *context = setupContext(MODBUS_PORT, BAUD_RATE);

    // close ModBus communication (don't forget to do this)
    modbus_close(context);
    return 0;
}
```

</blockquote>
    
</details>

<!-- ----------------------------------------------------------------------------------------------- -->
<!-- addSlave() -->

<details>
<summary id="Node485-3"><strong>addSlave()</strong></summary>

<blockquote>

### Description
Add a new Node485 module to the system. After adding it, the master computer can read data from the module. 
The libmodbus library is required for using this function.

### Syntax
- `addSlave(slaveList, slaveAmount, newID)`

### Return Type
`struct slave *` data type. Reallocates space whenever a new module is added, including if the list was origonally
empty. 

### Parameters
- `slaveList`: `struct slave *` data type. List of struct slaves which includes the slave IDs and current register values. 
- `slaveAmount`: `int` data type. Number of slaves before new slave is added.
- `newID`: `int` data type. The slave ID of the newly added slave. 

### Example
```c
#include "judahModBus.h"

int main (void) {
    // setup ModBus communication
    modbus_t *context = setupContext("\\\\.\\COM10", 9600);

    // add new slave with id of 1 and registers all set to -1 as default (65535 in uint16_t)
    struct slave *listOfSlaves;
    int slaveAmount = 0;
    int newID = 1;
    listOfSlaves = NULL; // necessary to avoid crashing (uses realloc)
    listOfSlaves = addSlave(listOfSlaves, slaveAmount, newID);
    slaveAmount++;

    modbus_close(context);
    return 0;
}
```

</blockquote>
    
</details>

<!-- ----------------------------------------------------------------------------------------------- -->
<!-- readSlave() -->

<details>
<summary id="Node485-4"><strong>readSlave()</strong></summary>

<blockquote>

### Description
Request data from a specific slave and store it in the list of slaves. The libmodbus library is required for using this function.

### Syntax
- `readSlave(ctx, s)`

### Return Type
`struct slave` data type. Returns the newly updated registers but same slave ID. 

### Parameters
- `ctx`: `modbus_t *` data type. The context for the ModBus communication setup using the setupContext() function from judahModBus.h.
- `s`: `struct slave` data type. The variable that contains the slave ID and registers. 

### Example
```c
#include "judahModBus.h"

int main (void) {
    // setup ModBus communication
    modbus_t *context = setupContext("\\\\.\\COM10", 9600);

    // add new slave with id of 1 and registers all set to -1 as default (65535 in uint16_t)
    struct slave *listOfSlaves = NULL;
    int mySlaveID = 1;
    listOfSlaves = addSlave(listOfSlaves, 0, mySlaveID);

    // read data from the Node485 module with slave ID 1
    *(listOfSlaves + 0) = readSlave(context, listOfSlaves[0]);

    modbus_close(context);
    return 0;
}
```

</blockquote>
    
</details>
