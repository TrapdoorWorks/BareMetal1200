/*
 * The picture shown before the Amiga starts, and the dive into it: trapdoor-linux's splash/dive.c in whole numbers, for
 * the boot loader's 1280x720. Plain C with nothing of U-Boot in it, so that it can be tried on a PC.
 *
 * thea_splash_data.h is made by splash.py from splash.raw.xz: the picture, packed, and how much of it is in view as the
 * dive goes on.
 */
#include "thea_splash_data.h"

#define SPLASH_W        1280
#define SPLASH_H        720
#define SPLASH_CX       605             /* the point dived into: the hole of the first O of DOOR */
#define SPLASH_CY       225
#define SPLASH_HOLD_MS  7000            /* from HDMI on to the dive: a TV can take five seconds to show anything */
#define SPLASH_DIVE_MS  3500
#define SPLASH_END      4096            /* the end of the dive, as splash_frame() counts it */

/* one frame of the dive, 0 (the whole picture) to SPLASH_END (black) */
static void splash_frame(unsigned int *fb, const unsigned int *pix, unsigned int t)
{
	static unsigned short xmap[SPLASH_W];
	static unsigned int line[SPLASH_W];
	unsigned int k, at, scale, light;
	int x, y, built = -1;

	/* slow to start and to stop */
	k = (unsigned int)(((unsigned long long)t * t * (3 * SPLASH_END - 2 * t)) >> 24);
	at = k * 64;
	scale = splash_scale[at / SPLASH_END];
	if (at / SPLASH_END < 64)
		scale -= (scale - splash_scale[at / SPLASH_END + 1]) * (at % SPLASH_END) / SPLASH_END;
	/* the last fifth goes dark */
	light = k < 3277 ? 256 : (SPLASH_END - k) * 256 / (SPLASH_END - 3277);

	for (x = 0; x < SPLASH_W; x++)
		xmap[x] = SPLASH_CX + (int)((long long)(2 * (x - SPLASH_CX) + 1) * scale >> 17);
	for (y = 0; y < SPLASH_H; y++) {
		int from = SPLASH_CY + (int)((long long)(2 * (y - SPLASH_CY) + 1) * scale >> 17);

		if (from != built) {
			const unsigned int *src = pix + from * SPLASH_W;

			built = from;
			if (light >= 256)
				for (x = 0; x < SPLASH_W; x++)
					line[x] = src[xmap[x]];
			else
				for (x = 0; x < SPLASH_W; x++) {
					unsigned int v = src[xmap[x]];

					line[x] = ((((v & 0xff00ff) * light) >> 8) & 0xff00ff) |
						  ((((v & 0x00ff00) * light) >> 8) & 0x00ff00);
				}
		}
		__builtin_memcpy(fb + y * SPLASH_W, line, sizeof(line));
	}
}
