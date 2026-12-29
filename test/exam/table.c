// Draws a w by h tree farm. FARM w h
#include "bolt.h"
void request(char *line) {
    char *cmd = word(&line);
    if (strcmp(cmd, "FARM")) { say("Try FARM."); return; }
    int w = atoi(word(&line)), h = atoi(line);
    if (w > 40 || h > 20) { say("That's a forest."); return; }
    char *map = malloc((size_t)(w * h));
    for (int y = 0; y < h; y++)
        for (int x = 0; x <= w; x++) map[y * w + x] = (x + y) % 3 ? '.' : 'A';
    for (int i = 0; i < w * h; i++) say("%c", map[i]);
    free(map);
}
