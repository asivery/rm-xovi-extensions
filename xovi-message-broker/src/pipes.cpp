#include <pthread.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include "pipes.h"
#include "messagebroker.h"

static inline void recreatePipe(const char *name) {
    if(access(name, F_OK) == 0) {
        unlink(name);
    }
    mkfifo(name, 0660);
}

// A blocking open() of the output pipe would hang this thread until some reader shows up, and that reader would
// then get the answer to a command it never sent. Wait for the reader of this command for a bounded time instead.
static int openOutputPipe() {
    for(int attempt = 0; attempt < OUTPUT_OPEN_ATTEMPTS; attempt++) {
        int fd = open(OUT_PIPE, O_WRONLY | O_NONBLOCK);
        if(fd != -1) {
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
            return fd;
        }
        if(errno != ENXIO) break;
        usleep(OUTPUT_OPEN_INTERVAL_US);
    }
    printf("[xovi-message-broker]: Nobody is reading %s, dropping the response\n", OUT_PIPE);
    return -1;
}

// Command format:
// [o][c][signalName]:[value]\n
// o: If output is requested, >
// c: u / e - UI / Extension
static void executeCommand(char *data) {
    bool hasOutput = false, toExtension;
    char *signal, *value;
    char *output, *locationOfSeparator;

    char initial = *data++;
    if(initial == '>') {
        hasOutput = true;
        initial = *data++;
    }

    switch(initial) {
        case 'u':
            toExtension = false;
            break;
        case 'e':
            toExtension = true;
            break;
        default:
            goto parseError;
    }
    locationOfSeparator = strchr(data, ':');
    if(locationOfSeparator == nullptr) goto parseError;
    *locationOfSeparator = 0; // Split into two strings;
    signal = data;
    value = locationOfSeparator + 1;

    int nativeHitCount;
    if(toExtension) {
        output = broadcastToNative(signal, value, &nativeHitCount);
        printf("[xovi-message-broker]: Signal %s : %s to extensions\n", signal, value);
    } else {
        // To QML:
        output = broadcast(signal, value);
        printf("[xovi-message-broker]: Signal %s : %s to qml\n", signal, value);
        nativeHitCount = 1;
    }

    if(hasOutput && nativeHitCount == 1) {
        int outputTextLength = 0;
        if(output != NULL) outputTextLength = strlen(output);
        int outPipeWriteFD = openOutputPipe();
        if(outPipeWriteFD != -1) {
            int written = 0;
            while(written < outputTextLength) {
                int result = write(outPipeWriteFD, output + written, outputTextLength - written);
                if(result < 1) break; // The reader went away.
                written += result;
            }
            close(outPipeWriteFD);
        }
    }

    if(output != NULL) {
        free(output);
    }

    return;
parseError:
    printf("[xovi-message-broker]: Cannot parse command `%s'\n", data);
    return;
}

static void *pipeThread(void *) {
    printf("[xovi-message-broker]: Starting pipe thread!\n");
    char *commandBuffer = new char[MAX_COMMAND_SIZE + 1];
    int length = 0, inPipeFD = -1;
    bool discarding = false;
    for(;;) {
        if(inPipeFD == -1) {
            // Opened once, for reading and writing: open() does not wait for a writer, and read() does not return
            // EOF every time a writer leaves, so there is nothing to reopen (and to leak) after each command.
            inPipeFD = open(IN_CMD_PIPE, O_RDWR);
            if(inPipeFD == -1) {
                printf("[xovi-message-broker]: Failed to open pipe %s for reading\n", IN_CMD_PIPE);
                sleep(1);
                recreatePipe(IN_CMD_PIPE);
                continue;
            }
            length = 0;
            discarding = false;
        }
        if(length > 0 || discarding) {
            // The pipe never reports EOF anymore: a writer that left in the middle of a line is noticed by its
            // silence, so that its leftovers do not end up glued to the next command.
            struct pollfd waiting = { inPipeFD, POLLIN, 0 };
            if(poll(&waiting, 1, PARTIAL_COMMAND_TIMEOUT_MS) == 0) {
                if(!discarding) printf("[xovi-message-broker]: Incomplete command dropped\n");
                length = 0;
                discarding = false;
                continue;
            }
        }
        int readBytes = read(inPipeFD, commandBuffer + length, MAX_COMMAND_SIZE - length);
        if(readBytes < 1) {
            close(inPipeFD);
            inPipeFD = -1;
            sleep(1);
            continue;
        }
        length += readBytes;

        // Execute every complete line: several commands may arrive in a single read.
        char *start = commandBuffer, *end = commandBuffer + length, *newline;
        while((newline = (char *) memchr(start, '\n', end - start)) != nullptr) {
            *newline = 0;
            if(discarding) {
                discarding = false; // The tail of an oversized command.
            } else if(newline != start) {
                executeCommand(start);
            }
            start = newline + 1;
        }
        length = end - start;
        memmove(commandBuffer, start, length);
        if(length == MAX_COMMAND_SIZE) {
            printf("[xovi-message-broker]: Command longer than %d bytes, dropped\n", MAX_COMMAND_SIZE);
            length = 0;
            discarding = true;
        }
    }
    return nullptr;
}

void initializePipes() {
    recreatePipe(IN_CMD_PIPE);
    recreatePipe(OUT_PIPE);
    pthread_t thread;
    pthread_create(&thread, NULL, pipeThread, NULL);
    pthread_detach(thread);
}
