CC      = gcc
CFLAGS  = -Wall -Wextra -Werror -O2 -std=c11 -D_POSIX_C_SOURCE=200809L -Iinclude
LDFLAGS = -pthread

SRCS    = src/main.c src/config.c src/priority_queue.c src/logger.c src/ami_client.c src/controller.c
OBJS    = $(SRCS:.c=.o)
TARGET  = mini_so_pabx

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

src/%.o: src/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJS) $(TARGET)

run: $(TARGET)
	./$(TARGET) config.txt

.PHONY: all clean run
