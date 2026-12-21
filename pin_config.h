#pragma once
// One codebase, three boards. The 1.75 round ball is the default; the 2.06 watch is
// built with -DTP_BOARD_206 (see docs/BOARD-2.06.md), the 1.46 round LCD with
// -DTP_BOARD_146 (see docs/BOARD-1.46.md). Everything that differs
// between the boards lives in the two board_*.h files and in touchdrv.h.
#ifdef TP_BOARD_206
#include "board_206.h"
#elif defined(TP_BOARD_146)
#include "board_146.h"
#else
#include "board_175.h"
#endif
