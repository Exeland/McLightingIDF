/*
 * @FilePath: palettes.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#ifndef MAIN_PALETTES_H_
#define MAIN_PALETTES_H_

#include "FX.h"

extern CRGBPalette16 currentPalette;
extern const TProgmemPalette16 myRedWhiteBluePalette_p;

// #include "FastLED.h"

void SetupTotallyRandomPalette(void);
void SetupBlackAndWhiteStripedPalette(void);
void SetupPurpleAndGreenPalette(void);

#endif /* MAIN_PALETTES_H_ */
