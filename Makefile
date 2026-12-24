CC = gcc
TARGET = Node485-Studio.exe
RES = app.res

# Include paths (updated for GTK4 and your current src/ UI/ core/ folders)
CFLAGS = -std=c99 -Wall \
         -I./src \
         -I./UI \
         -I./UI/judahFile \
         -I./UI/judahModules \
         -I./UI/judahD2D \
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
       UI/judahD2D/judahD2D.c \
       core/judahModBus/judahModBus.c \
       core/libmodbus-3.2.0/src/modbus.c \
       core/libmodbus-3.2.0/src/modbus-data.c \
       core/libmodbus-3.2.0/src/modbus-rtu.c \
       core/libmodbus-3.2.0/src/modbus-tcp.c

# Default ('make'): fast build WITH console window for debugging
debug: $(RES)
	$(CC) $(SRCS) $(RES) -o $(TARGET) $(CFLAGS) $(LDFLAGS)

# Release ('make release'): build WITHOUT console window
release: $(RES)
	$(CC) $(SRCS) $(RES) -o $(TARGET) $(CFLAGS) $(LDFLAGS) -mwindows

# Compile Windows icon resource from app.rc -> app.res
$(RES): app.rc UI/assets/nodeLogo.ico
	windres app.rc -O coff -o $(RES)

clean:
	rm -f $(TARGET) $(RES)

.PHONY: debug release clean