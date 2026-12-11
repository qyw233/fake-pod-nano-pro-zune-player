/*
 * tour.h - scripted walk through every screen, inside one running instance.
 */
#ifndef TOUR_H
#define TOUR_H

#include <stdbool.h>
#include <stdint.h>

/* start the tour; snapshots are written as "<prefix>_NN_<name>.bmp" */
void tour_start(int script, const char *prefix, uint32_t step_gap_ms);

/* call once per frame; returns true when the tour finished */
bool tour_poll(uint32_t now_ms);

#endif /* TOUR_H */

