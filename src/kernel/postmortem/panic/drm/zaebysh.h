#pragma once
#include <stdint.h>

/* Дохлый Заёбыш для экрана паники. Руками не править, рисует
 * assets/mascot/zaebysh.py --header из PureC-OS-Test-DIST
 */
#define ZAEBYSH_W 40
#define ZAEBYSH_H 36

static inline uint32_t zaebysh_color(char c)
{
  switch (c)
  {
  case 'K': return 0x1B1630;
  case 'F': return 0x705CD6;
  case 'D': return 0x503FA6;
  case 'L': return 0x9886F0;
  case 'W': return 0xF5F3FF;
  case 'B': return 0x3A2C7A;
  case 'P': return 0xF08CAA;
  case 'J': return 0xBE8454;
  case 'Y': return 0xFAD05A;
  default: return 0;
  }
}

static const char zaebysh_rows[ZAEBYSH_H][ZAEBYSH_W + 1] = {
    ".................Y......................",
    "................YYY.....................",
    ".................Y......................",
    "..........W.............Y...............",
    ".........WWW...KKK.....YYY..............",
    "..........W...KFFFK.....Y...............",
    "...........K..KFFFK.....................",
    ".......KKKKFKKKFFFKK....................",
    ".....KKFFFFFFFFFFFFFKK..................",
    "..K.KDDFFFFFFFFFFLLFFFKKKKKK............",
    ".KFKKDDFFFFFFFFFFFFFLFFFFFFFK...........",
    ".KFDDDDFFFFFBFKFFFKFFLFFFFKK............",
    ".KFDDDDFDFFFBFKKFKKFFLFFKKKKK...........",
    ".KFDDDDDFFFFBFFKKKFFFFFFFFFFFK..........",
    ".KFDDDDFFFFFBFFKKKFFFFFFFFKKK...........",
    ".KFDDDDFFKFFBFKKFKKFFFFFKKKK............",
    "..KKKDDFFKFFBFKFFFKFFFFFFFFFK...........",
    "....KDDFFKFFFFFFFFFFFFFFFFKK............",
    "....KDDPPKFFFFFFFFFFFLFFKK..............",
    "....KDDPPKFFFFFFFFFFFFFFKK..............",
    "....KDDPPKFFFFFFFFFFFFFFFFKKK...........",
    "..KKKDDFFKFFBFKFFFKFFFFFFFFFFK..........",
    ".KFDDDDFFKFFBFKKFKKFFFFFKKKKKFK.........",
    ".KFDDDDDFFFFBFFKKKFFFFFFFFKKKK..........",
    ".KFDDDDFDFFFBFFKKKFFFFFFFFFFFK..........",
    ".KFDDDDFFFFFBFKKFKKFFFFFKKKKK...........",
    ".KFDDDDFFFFFBFKFFFKFFFFFFFK.............",
    ".KFKKDDDDDDDDDDDDDDFFFFFFFK.............",
    "..K.KDDDDDDDDDDDDDDFFFKKKK..............",
    ".....KKFFFFFFFDFFFFFKK..................",
    ".......KFFFKFKKKKFKK....................",
    ".......KFFFKK....K......................",
    ".......KFFFK............................",
    "........KKK.............................",
    ".............................JJJJJJJJJJ.",
    "..........................JJJJJJJJJJJ...",
};
