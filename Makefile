CC = gcc
TARGET = Node485-Studio.exe

# Include paths (updated for GTK4 and your current src/ UI/ core/ folders)
CFLAGS = -std=c99 -Wall \
         -I./src \
         -I./UI \
         -I./UI/judahFile \
         -I./UI/judahModules \
         -I./core/judahModBus \
         -I./core/libmodbus-3.2.0/src \
         $(shell pkg-config --cflags gtk4)

# Linker flags (GTK4 via pkg-config + -lws2_32 required by libmodbus on Windows)
LDFLAGS = $(shell pkg-config --libs gtk4) -lws2_32

# Source files (compiling libmodbus directly from source, just like before)
SRCS = src/main.c \
       UI/judahUI.c \
       UI/judahFile/judahFile.c \
       UI/judahModules/judahModules.c \
       core/judahModBus/judahModBus.c \
       core/libmodbus-3.2.0/src/modbus.c \
       core/libmodbus-3.2.0/src/modbus-data.c \
       core/libmodbus-3.2.0/src/modbus-rtu.c \
       core/libmodbus-3.2.0/src/modbus-tcp.c

# Default ('make'): fast build WITH console window for debugging
debug:
	$(CC) $(SRCS) -o $(TARGET) $(CFLAGS) $(LDFLAGS)

# Release ('make release'): build WITHOUT console window
release:
	$(CC) $(SRCS) -o $(TARGET) $(CFLAGS) $(LDFLAGS) -mwindows

clean:
	rm -f $(TARGET)

.PHONY: debug release clean