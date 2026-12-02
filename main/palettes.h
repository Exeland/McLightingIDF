#ifndef MAIN_PALETTES_H_
#define MAIN_PALETTES_H_

#include "FX.h"

extern CRGBPalette16 currentPalette;
extern const TProgmemPalette16 myRedWhiteBluePalette_p;

//#include "FastLED.h"

void SetupTotallyRandomPalette(void);
void SetupBlackAndWhiteStripedPalette(void);
void SetupPurpleAndGreenPalette(void);

#endif /* MAIN_PALETTES_H_ */
