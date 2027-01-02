/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#ifndef PSYQ_STDLIB_H
#define PSYQ_STDLIB_H

#if defined(_MSC_VER) && !defined(__clang__)
  #include <../ucrt/stdlib.h>
#else
  #include_next <stdlib.h>
#endif

#include "rand.h"

#endif
