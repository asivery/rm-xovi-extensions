#pragma once
#define IN_CMD_PIPE "/run/xovi-mb"
#define OUT_PIPE "/run/xovi-mb-out"
#define MAX_COMMAND_SIZE 1024
// How long a response waits for its reader: 100 x 50 ms
#define OUTPUT_OPEN_ATTEMPTS 100
#define OUTPUT_OPEN_INTERVAL_US 50000
// A command must be complete (newline included) this long after its last byte
#define PARTIAL_COMMAND_TIMEOUT_MS 1000
void initializePipes();
