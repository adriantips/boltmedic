// Remembers the last 8 visitors. SEEN name, WHO n-th-last
#include "bolt.h"
static char *seen[8];
static int next;
void request(char *line) {
    char *cmd = word(&line);
    if (!strcmp(cmd, "SEEN")) {
        char *copy = malloc(strlen(line) + 1);
        strcpy(copy, line);
        free(seen[next % 8]);
        seen[next++ % 8] = copy;
        say("Hello %s.", copy);
    }
    else if (!strcmp(cmd, "WHO")) say("It was %s.", seen[(next - atoi(line)) % 8]);
    else say("Try SEEN or WHO.");
}
