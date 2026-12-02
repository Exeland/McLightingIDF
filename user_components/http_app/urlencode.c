/*
 * urlencode.c
 *
 *  Created on: Dec 23, 2021
 *      Author: exeland
 */

#include <stdlib.h>

#include "urlencode.h"

void url_decode(char *output, const char *input)
{
  while(*input)
  {
    if(*input == '%')
    {
      char buffer[3] = { input[1], input[2], 0 };
      *output++ = strtol(buffer, NULL, 16);
      input += 3;
    }
    else
    {
      *output++ = *input++;
    }
  }

  *output = 0; //null terminate
}
