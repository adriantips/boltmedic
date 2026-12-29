// lights: which bulbs on the string are lit.
//   EVERY step length     COLOUR bulb     SHOWS
#include "bolt.h"

static const char *colours[] = { "red", "green", "gold", "blue" };
static int shows, lit_ever;

PULSE("EVERY 3 24", "COLOUR 7", "EVERY 5 40", "SHOWS", "EVERY 1 8", "COLOUR 12");
LETHAL("EVERY 0 24");

static void every(int step, int length) {
    int lit = 0;
    if (length < 0 || length > 200) { say("That string is too long."); return; }
    if (step <= 0) { say("The step has to be at least 1."); return; }
    for (int i = 0; i < length; i += step) lit++;
    shows++;
    lit_ever += lit;
    say("%d of %d bulbs lit.", lit, length);
}

static void colour(int bulb) {
    if (bulb < 0) { say("Count from the plug."); return; }
    say("Bulb %d is %s.", bulb, colours[bulb % 4]);
}

void request(char *line) {
    char *cmd = word(&line);
    if (!strcmp(cmd, "EVERY"))       { int s = atoi(word(&line)); every(s, atoi(word(&line))); }
    else if (!strcmp(cmd, "COLOUR")) colour(atoi(word(&line)));
    else if (!strcmp(cmd, "SHOWS")) say("%d shows, %d bulbs lit.", shows, lit_ever);
    else say("Try EVERY, COLOUR or SHOWS.");
}
