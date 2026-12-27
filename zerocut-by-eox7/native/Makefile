CC      ?= gcc
CFLAGS  := -O3 -std=c11 -Wall -Wextra -Wpedantic -D_POSIX_C_SOURCE=200809L -pthread
LDFLAGS := -lm -pthread
TARGET  := cineforja
SRCS    := main.c engine.c audio_ai.c export_hdr.c http_server.c neural_engine.c
OBJS    := $(SRCS:.c=.o)

PREFIX  ?= /usr/local

.PHONY: all clean test install rebuild

all: $(TARGET)

rebuild: clean all

$(TARGET): $(OBJS)
	$(CC) $(OBJS) -o $(TARGET) $(LDFLAGS)
	chmod 755 $(TARGET)
	@echo "Compilado con exito: ./$(TARGET) (0 dependencias web)"

%.o: %.c cineforja.h
	$(CC) $(CFLAGS) -c $< -o $@

test: $(TARGET)
	./$(TARGET) --selftest

install: $(TARGET)
	install -d $(DESTDIR)$(PREFIX)/bin
	install -d $(DESTDIR)$(PREFIX)/share/cineforja
	install -m 755 $(TARGET) $(DESTDIR)$(PREFIX)/bin/$(TARGET)
	install -m 644 editor.html $(DESTDIR)$(PREFIX)/share/cineforja/editor.html

clean:
	rm -f $(OBJS) $(TARGET) /tmp/cineforja_*.wav /tmp/cineforja_*.mp4 /tmp/cineforja_*.ppm
