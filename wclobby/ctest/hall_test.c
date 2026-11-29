/*
 *  A native pilot in the browser page's public lobby (wclobby_hall_*), for
 *  ctest/hall-page.mjs: it enters, then takes commands on stdin and prints
 *  what happens on stdout, one event a line.
 *
 *  Usage: hall_test SERVER ORIGIN HALL NAME
 *    ORIGIN  "-" derives it from SERVER, "" sends none
 *    HALL    a lobby's code ("-": the public row)
 *
 *  Commands:  say TEXT | room CODE GAME FREE | room - | ask
 *             host CODE SEATS (a game room of the C API, to be joined) | quit
 *  Events:    IN n | LINE text | SAID rc | PILOTS n | ROOM code game free | ROOMS OVER
 *             HOSTING code | GUEST id state | PAGE id json | ERROR text
 */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "wclobby.h"

static void logger(int level, const char *msg) {
    fprintf(stderr, "  [lobby %d] %s\n", level, msg);
}

#define OUT(...)              \
    do {                      \
        printf(__VA_ARGS__);  \
        fflush(stdout);       \
    } while (0)

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "usage: hall_test SERVER ORIGIN HALL NAME\n");
        return 2;
    }
    wclobby_set_logger(logger);
    const char *origin = strcmp(argv[2], "-") == 0 ? NULL : argv[2];
    const char *code = strcmp(argv[3], "-") == 0 ? NULL : argv[3];
    char err[256];
    wclobby_hall_t *hall = wclobby_hall_enter(argv[1], origin, code, argv[4], "WC1", err, sizeof err);
    if (!hall) {
        OUT("ERROR %s\n", err);
        return 1;
    }
    OUT("IN %d\n", wclobby_hall_pilots(hall));

    wclobby_t *room = NULL;
    int states[256] = { 0 };
    int pilots = -1, asking = 0;
    char line[512], text[256], game[32];
    for (;;) {
        struct pollfd in = { 0, POLLIN, 0 };
        if (poll(&in, 1, 100) > 0) {
            if (!fgets(line, sizeof line, stdin)) {
                break;
            }
            line[strcspn(line, "\r\n")] = 0;
            if (strncmp(line, "say ", 4) == 0) {
                OUT("SAID %d\n", wclobby_hall_say(hall, line + 4));
            } else if (strcmp(line, "room -") == 0) {
                wclobby_hall_set_room(hall, NULL, NULL, 0);
            } else if (strncmp(line, "room ", 5) == 0) {
                int free_seats = 0;
                if (sscanf(line + 5, "%63s %31s %d", text, game, &free_seats) == 3) {
                    wclobby_hall_set_room(hall, text, game, free_seats);
                }
            } else if (strcmp(line, "ask") == 0) {
                wclobby_hall_ask_rooms(hall);
                asking = 1;
            } else if (strncmp(line, "host ", 5) == 0 && !room) {
                int seats = 2;
                sscanf(line + 5, "%63s %d", text, &seats);
                wclobby_options_t o = { 0 };
                o.server = argv[1];
                o.code = text;
                o.origin = origin;
                o.create_max_players = (uint16_t)seats;
                room = wclobby_connect(&o, err, sizeof err);
                if (room) {
                    OUT("HOSTING %s %d\n", text, wclobby_self_id(room));
                } else {
                    OUT("ERROR %s\n", err);
                }
            } else if (strcmp(line, "quit") == 0) {
                break;
            }
        }
        while (wclobby_hall_take_line(hall, text, sizeof text)) {
            OUT("LINE %s\n", text);
        }
        if (wclobby_hall_pilots(hall) != pilots) {
            pilots = wclobby_hall_pilots(hall);
            OUT("PILOTS %d\n", pilots);
        }
        if (asking) {
            int free_seats = 0, r;
            while ((r = wclobby_hall_take_room(hall, text, 64, game, sizeof game, &free_seats)) == 1) {
                OUT("ROOM %s %s %d\n", text, game, free_seats);
            }
            if (r < 0) {
                OUT("ROOMS OVER\n");
                asking = 0;
            }
        }
        if (room) {
            for (uint16_t id = 0; id < wclobby_max_players(room); id++) {
                int s = wclobby_peer_state(room, id, NULL);
                if (s != states[id]) {
                    states[id] = s;
                    OUT("GUEST %u %d\n", id, s);
                }
            }
            uint16_t from;
            wclobby_buf_t buf;
            while (wclobby_recv_page(room, 0, &from, &buf) == 1) {
                OUT("PAGE %u %.*s\n", from, (int)(buf.len > 4 ? buf.len - 4 : 0), (const char *)buf.data + 4);
                wclobby_buf_free(&buf);
            }
        }
    }
    if (room) {
        wclobby_close(room);
    }
    wclobby_hall_leave(hall);
    OUT("LEFT\n");
    return 0;
}
