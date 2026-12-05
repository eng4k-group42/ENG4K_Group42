# Laptop tests for the plain-C firmware files. Works with clang (macOS) or gcc.
#   make        build + run the C tests, then check the frames against the dashboard parser
#   make clean

CC      ?= cc
CFLAGS  := -std=c11 -Wall -Wextra -Werror -O1 -I../main \
           -DTEMP_SENSORS_FITTED=1 -DCURRENT_SENSOR_FITTED=1
SRCS    := test_main.c ../main/fault_state_machine.c ../main/balancing.c \
           ../main/telemetry.c ../main/soh_features.c

# Path to the dashboard's tools folder in the ML repo. Change it if yours is elsewhere.
DASHBOARD_TOOLS ?= ../../../ENG4K_Group42/dashboard/tools

all: run

test_bms: $(SRCS) ../main/*.h
	$(CC) $(CFLAGS) -o $@ $(SRCS) -lm

run: test_bms
	./test_bms
	python3 check_frames.py frames.txt $(DASHBOARD_TOOLS)

clean:
	rm -f test_bms frames.txt

.PHONY: all run clean
