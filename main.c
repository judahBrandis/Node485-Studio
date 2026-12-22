#include "raylib.h"
#include "judahUI.h"
#include "judahModBus.h"

// home page, 2D view, 3D view, analysis view
enum {HOME, D2, D3, ANALYSIS}; 

int detectModules = 0;

int main (void) {
    // baud rate
    const int BAUD_RATE = 9600;
    
    // the port in which the RS485 to USB adapter connects
    // later I should make it changeable in the UI
    const char *MODBUS_PORT = "\\\\.\\COM10";

    // list of Node485 modules connected
    struct slave *Node485List;
    int slaveAmount = 0;
    int slaveId = 1; // for testing purposes, id will be set to 1
    Node485List = addSlave(Node485List, slaveAmount, slaveId);
    slaveAmount++;

    SetConfigFlags(FLAG_WINDOW_RESIZABLE); // makes it so that the window can be stretched 

    // Create window the same size as screen
    InitWindow(800, 450, "Node485 - v0.11");
    SetExitKey(KEY_NULL); // Disables ESC closing the window

    // set FPS
    SetTargetFPS(60);

    // setup ModBus communication
    modbus_t *context = setupContext(MODBUS_PORT, BAUD_RATE);

    // What happens while window is open
    while (!WindowShouldClose())    // Detect window close button or ESC key
    {
        // keep getting new values in case window is stretched
        const int screenWidth = GetMonitorWidth(0);
        const int screenHeight = GetMonitorHeight(0);
        
        // Draw background
        BeginDrawing();
            ClearBackground(RAYWHITE);
            DrawRectangle(0, 0, screenWidth, 0.05 * screenHeight, LIGHTGRAY);

            if (createButton(0.01, 0.5, 0.15, BLACK, LIGHTGRAY, "My Button"))
                readSlave(context, *(Node485List+0)); // only including the +0 to easily see what's happening
        EndDrawing();
    }

    // Remove and deallocate window
    // Close window and OpenGL context
    CloseWindow();        

    return 0;
}