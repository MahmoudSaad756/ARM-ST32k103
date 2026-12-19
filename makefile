CC  := arm-none-eabi-gcc
AS  := arm-none-eabi-as
LD  := arm-none-eabi-ld
CPY := arm-none-eabi-objcopy

OUTPUT_DIR := build
OBJ_DIR    := build
SRC_DIR    := Src
INC_DIR    := Includes
LINKER_DIR := Linker

MACH   := cortex-m3
CFLAGS := -c -mcpu=$(MACH) -I. -I$(INC_DIR) -I$(SRC_DIR) -mthumb -mfloat-abi=soft -std=gnu11 -Wall -O0
LDFLAGS:= -mcpu=$(MACH) -mthumb -mfloat-abi=soft --specs=nosys.specs -T $(LINKER_DIR)/stm32_ls.ld -Wl,-Map=$(OUTPUT_DIR)/final.map

# Source files located in Src folder
SRCS := $(wildcard $(SRC_DIR)/*.c)

# Object files placed in build directory
OBJS := $(patsubst $(SRC_DIR)/%.c, $(OBJ_DIR)/%.o, $(SRCS))

# Output executables
TARGET := $(OUTPUT_DIR)/final.elf
HEX    := $(OUTPUT_DIR)/final.hex

all: $(TARGET) $(HEX)

$(OBJ_DIR):
ifeq ($(OS),Windows_NT)
	-if not exist $(OBJ_DIR) mkdir $(OBJ_DIR)
else
	-mkdir -p $(OBJ_DIR)
endif

# Link object files to create the ELF executable
$(TARGET): $(OBJS) | $(OBJ_DIR)
	$(CC) $(LDFLAGS) -o $@ $^

# Create HEX file from ELF
$(HEX): $(TARGET)
	$(CPY) -O ihex $< $@

# Compile source files from Src into object files in build
$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

.PHONY: all clean

# Remove build artifacts while keeping the build directory
clean:
ifeq ($(OS),Windows_NT)
	-if exist $(OUTPUT_DIR) del /q $(OUTPUT_DIR)\*
else
	-rm -f $(OUTPUT_DIR)/*
endif