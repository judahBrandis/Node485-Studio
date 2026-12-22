CC = gcc

# Include paths
CFLAGS = -std=c99 -Wall \
         -I./raylib/include \
         -I./judahUI \
         -I./judahModBus \
         -I./libmodbus-3.2.0/src

# Linker flags (-lws2_32 is required by libmodbus on Windows)
LDFLAGS = -L./raylib/lib -lraylib -lopengl32 -lgdi32 -lwinmm -lws2_32

# Source files
SRCS = main.c \
       judahUI/judahUI.c \
       judahModBus/judahModBus.c \
       libmodbus-3.2.0/src/modbus.c \
       libmodbus-3.2.0/src/modbus-data.c \
       libmodbus-3.2.0/src/modbus-rtu.c \
       libmodbus-3.2.0/src/modbus-tcp.c

# Default ('make'): fast build WITH console window for debugging
debug:
	$(CC) $(SRCS) -o Node485.exe $(CFLAGS) $(LDFLAGS)

# Release ('make release'): standalone executable WITHOUT console window
release:
	$(CC) $(SRCS) -o Node485.exe $(CFLAGS) $(LDFLAGS) -static -mwindows