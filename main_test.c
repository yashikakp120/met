/***************************************************************************
 * @file                    main.c
 * @author                  Yashika Kundranda Ponnappa
 * @date                    02/12/2026
 * @matriculation number    6141488
 * @e-mail contact          yk120@email.uni-freiburg.de
 *
 * @brief Exercise 6/7 - Option 3: Command line tool for the MSP430
 *        The board is controlled with text commands over the serial
 *        interface (9600 baud, 8N1, e.g. PuTTY). Type "help" for a list.
 *
 *        Commands (add -v for verbose feedback, e.g. "led d1 on -v"):
 *          help
 *          led <d1..d7|d9|all> <on|off>
 *          enable <d1..d7|d9|all>  /  disable <d1..d7|d9|all>
 *          button <pb1..pb6|all>
 *          adc <pot|ldr|ntc|all>
 *          tone <frequency 50-5000 Hz> <duration 10-5000 ms>
 *          heater <on|off>
 *          blink <d1..d7|d9> <count 1-50> <period 50-2000 ms>
 *        Special feature: blink - any key stops it, and the LED gets its
 *        old state back afterwards.
 *
 * All Pin Connections:
 * - P1.1 / P1.2  UART (fixed on the board)
 * - P1.0 - LED gn (D5)
 * - P1.3 - PB5 (X11)
 * - P1.4 - PB6 (X12)
 * - P1.5 - U_NTC (X9)        ADC A5
 * - P1.6 - LDR (K2)          ADC A6
 * - P1.7 - U_POT (X6)        ADC A7
 * - P3.2 - LED rt (D6)
 * - P3.4 - HEATER (X10)      heater + blue LED D7, jumper JP4 set
 * - P3.5 - JP3 right pin     yellow LED D9 (no cap on JP3)
 * - P3.6 - BUZZER (X1)       PWM TA0.2
 * - CON2: all 8 rows bridged with jumper caps
 *         P2.0 S0(2), P2.1 S1(2), P2.4 CK, P2.5 /CLR, P2.6 SR(2) -> D1-D4
 *         P2.2 S0(1), P2.3 S1(1), P2.7 QD(1)                     -> PB1-PB4
 ******************************************************************************/

#include <templateEMP.h>

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------
#define LINE_MAX      40     // longest command line
#define MAX_WORDS     5      // words per command (without -v)

// ---------------------------------------------------------------------------
// Global state
// ---------------------------------------------------------------------------
char line[LINE_MAX + 1];     // the line that is typed in
int  lineLen = 0;
char lineTooLong = 0;

char *word[MAX_WORDS];       // words of the command
int  wordCount = 0;
char verbose = 0;            // 1 if -v was given

unsigned char srLeds = 0;    // D1-D4 (bit 0 = D1), shift register 2
char heaterOn = 0;

// ---------------------------------------------------------------------------
// Small helpers for text
// ---------------------------------------------------------------------------

// compare two strings, 1 if they are the same
char same(const char *a, const char *b) {
  while (*a && *b) {
    if (*a != *b) return 0;
    a++;
    b++;
  }
  return (*a == 0 && *b == 0);
}

// turn a word into a number, -1 if it is not a number
long toNumber(const char *s) {
  long n = 0;
  if (*s == 0) return -1;
  while (*s) {
    if (*s < '0' || *s > '9') return -1;
    n = n * 10 + (*s - '0');
    if (n > 100000) return -1;      // far too big, stop here
    s++;
  }
  return n;
}

void error(const char *text) {
  serialPrint("ERROR: ");
  serialPrintln((char *)text);
}

void info(const char *text) {      // only printed in verbose mode
  if (verbose) serialPrintln((char *)text);
}

// ---------------------------------------------------------------------------
// Hardware: LEDs D1-D4 via shift register 2 (like Exercise 2)
// ---------------------------------------------------------------------------
void clockPulse(void) {
  P2OUT |= BIT4;
  P2OUT &= ~BIT4;
}

void writeSrLeds(void) {
  int i;
  P2OUT &= ~(BIT2 + BIT3);         // register 1: hold
  P2OUT |= BIT0;                   // register 2: shift right
  P2OUT &= ~BIT1;
  for (i = 3; i >= 0; i--) {       // D4 first, it ends up in QD
    if (srLeds & (1 << i)) P2OUT |= BIT6;
    else P2OUT &= ~BIT6;
    clockPulse();
  }
  P2OUT &= ~(BIT0 + BIT1);         // register 2: hold
}

// ---------------------------------------------------------------------------
// Hardware: buttons
// PB1-PB4 via shift register 1 (pressed = 1), PB5/PB6 direct (pressed = 0)
// returns bit 0 = PB1 ... bit 5 = PB6
// ---------------------------------------------------------------------------
unsigned char readButtons(void) {
  unsigned char b = 0;
  int i;

  P2OUT &= ~(BIT0 + BIT1);         // register 2: hold (keep LEDs)
  P2OUT |= BIT2 + BIT3;            // register 1: parallel load
  clockPulse();
  P2OUT &= ~BIT3;                  // register 1: shift right
  for (i = 3; i >= 0; i--) {       // QD has PB4, then PB3, PB2, PB1
    if (P2IN & BIT7) b |= (1 << i);
    if (i > 0) clockPulse();
  }
  P2OUT &= ~(BIT2 + BIT3);         // register 1: hold

  if (!(P1IN & BIT3)) b |= 0x10;   // PB5
  if (!(P1IN & BIT4)) b |= 0x20;   // PB6
  return b;
}

// ---------------------------------------------------------------------------
// Hardware: ADC (channel 5 = NTC, 6 = LDR, 7 = potentiometer)
// ---------------------------------------------------------------------------
int readAdc(int channel) {
  ADC10CTL0 &= ~ENC;                       // channel can only change with ENC = 0
  ADC10CTL1 = channel * INCH_1;            // INCH_1 = 0x1000 -> channel bits
  ADC10CTL0 |= ENC + ADC10SC;
  while (ADC10CTL1 & ADC10BUSY);
  return ADC10MEM;
}

// ---------------------------------------------------------------------------
// Hardware: heater (X10 also lights the blue LED D7)
// ---------------------------------------------------------------------------
void setHeater(char on) {
  heaterOn = on;
  if (on) P3OUT |= BIT4;
  else P3OUT &= ~BIT4;
}

// ---------------------------------------------------------------------------
// Hardware: tone on the buzzer with PWM (Timer A0, CCR2, 50 % duty cycle)
// ---------------------------------------------------------------------------
void playTone(int freq, int ms) {
  TA0CCR0 = (unsigned int)(1000000L / freq) - 1;   // SMCLK = 1 MHz
  TA0CCR2 = TA0CCR0 / 2;
  TA0CCTL2 = OUTMOD_7;
  P3SEL |= BIT6;
  TA0CTL = TASSEL_2 + MC_1 + TACLR;
  while (ms > 0) {
    __delay_cycles(1000);          // 1 ms
    ms--;
  }
  TA0CTL = MC_0;                   // stop
  P3SEL &= ~BIT6;                  // pin back to normal output (low)
}

// ---------------------------------------------------------------------------
// LEDs: find out which LED a name means and switch it
// returns 0 if the name is unknown
// ---------------------------------------------------------------------------
char ledIsOn(const char *name) {
  if (same(name, "d1")) return (srLeds & 0x01) != 0;
  if (same(name, "d2")) return (srLeds & 0x02) != 0;
  if (same(name, "d3")) return (srLeds & 0x04) != 0;
  if (same(name, "d4")) return (srLeds & 0x08) != 0;
  if (same(name, "d5")) return (P1OUT & BIT0) != 0;
  if (same(name, "d6")) return (P3OUT & BIT2) != 0;
  if (same(name, "d7")) return heaterOn;
  if (same(name, "d9")) return (P3OUT & BIT5) != 0;
  return 0;
}

char setLed(const char *name, char on) {
  unsigned char mask = 0;

  if (same(name, "d1")) mask = 0x01;
  else if (same(name, "d2")) mask = 0x02;
  else if (same(name, "d3")) mask = 0x04;
  else if (same(name, "d4")) mask = 0x08;

  if (mask) {                                    // D1-D4: shift register
    if (on) srLeds |= mask;
    else srLeds &= ~mask;
    writeSrLeds();
  } else if (same(name, "d5")) {
    if (on) P1OUT |= BIT0; else P1OUT &= ~BIT0;
  } else if (same(name, "d6")) {
    if (on) P3OUT |= BIT2; else P3OUT &= ~BIT2;
  } else if (same(name, "d7")) {                 // same line as the heater
    setHeater(on);
  } else if (same(name, "d9")) {
    if (on) P3OUT |= BIT5; else P3OUT &= ~BIT5;
  } else {
    return 0;
  }
  return 1;
}

// ---------------------------------------------------------------------------
// Command handlers
// ---------------------------------------------------------------------------
void cmdHelp(void) {
  serialPrintln("Commands (add -v for feedback):");
  serialPrintln("  led <d1..d7|d9|all> <on|off>");
  serialPrintln("  enable <led>  /  disable <led>");
  serialPrintln("  button <pb1..pb6|all>");
  serialPrintln("  adc <pot|ldr|ntc|all>");
  serialPrintln("  tone <50-5000 Hz> <10-5000 ms>");
  serialPrintln("  heater <on|off>");
  serialPrintln("  blink <d1..d7|d9> <1-50 times> <50-2000 ms>   (any key stops)");
}

const char *allLeds[] = {"d1", "d2", "d3", "d4", "d5", "d6", "d7", "d9"};

void cmdLed(void) {
  char on;
  int i;

  if (wordCount != 3) {
    error("use: led <d1..d7|d9|all> <on|off>");
    return;
  }

  if (same(word[2], "on")) on = 1;
  else if (same(word[2], "off")) on = 0;
  else {
    error("state must be on or off");
    return;
  }

  if (same(word[1], "all")) {
    for (i = 0; i < 8; i++) setLed(allLeds[i], on);
    if (verbose) serialPrintln(on ? "All LEDs enabled." : "All LEDs disabled.");
    return;
  }

  if (!setLed(word[1], on)) {
    error("unknown LED (use d1..d7, d9 or all)");
    return;
  }

  if (verbose) {
    serialPrint("LED D");                  // e.g. "LED D1 enabled."
    serialPrint(word[1] + 1);              // the number after the d
    serialPrintln(on ? " enabled." : " disabled.");
    if (same(word[1], "d7")) serialPrintln("(D7 shares the line with the heater)");
  }
}

// "enable d1" / "disable d1" does the same as "led d1 on" / "led d1 off"
void cmdEnable(char on) {
  if (wordCount != 2) {
    error(on ? "use: enable <d1..d7|d9|all>" : "use: disable <d1..d7|d9|all>");
    return;
  }
  word[2] = on ? "on" : "off";
  wordCount = 3;
  cmdLed();
}

void printButton(int number, unsigned char buttons) {
  serialPrint("PB");
  serialPrintInt(number);
  serialPrint(": ");
  serialPrintln((buttons & (1 << (number - 1))) ? "pressed" : "released");
}

void cmdButton(void) {
  unsigned char b;
  int i;

  if (wordCount != 2) {
    error("use: button <pb1..pb6|all>");
    return;
  }

  b = readButtons();

  if (same(word[1], "all")) {
    for (i = 1; i <= 6; i++) printButton(i, b);
    return;
  }

  // word must be "pb" + one digit 1-6
  if (word[1][0] == 'p' && word[1][1] == 'b' &&
      word[1][2] >= '1' && word[1][2] <= '6' && word[1][3] == 0) {
    i = word[1][2] - '0';
    if (verbose) {
      printButton(i, b);
    } else {
      serialPrintInt((b >> (i - 1)) & 1);      // short answer: 1 or 0
      serialPrintln("");
    }
  } else {
    error("unknown button (use pb1..pb6 or all)");
  }
}

// prints one analog value, in verbose mode also as voltage
void printAnalog(const char *name, int channel) {
  int value = readAdc(channel);
  int mv = (int)((long)value * 3300 / 1023);

  if (verbose) {
    serialPrint((char *)name);
    serialPrint(": ");
    serialPrintInt(value);
    serialPrint(" (");
    serialPrintInt(mv);
    serialPrintln(" mV)");
  } else {
    serialPrintInt(value);
    serialPrintln("");
  }
}

int analogChannel(const char *name) {      // -1 if unknown
  if (same(name, "ntc")) return 5;
  if (same(name, "ldr")) return 6;
  if (same(name, "pot")) return 7;
  return -1;
}

void cmdAdc(void) {
  int ch;

  if (wordCount != 2) {
    error("use: adc <pot|ldr|ntc|all>");
    return;
  }

  if (same(word[1], "all")) {
    verbose = 1;                       // names are needed to tell them apart
    printAnalog("POT", 7);
    printAnalog("LDR", 6);
    printAnalog("NTC", 5);
    return;
  }

  ch = analogChannel(word[1]);
  if (ch < 0) {
    error("unknown input (use pot, ldr, ntc or all)");
    return;
  }
  printAnalog(word[1], ch);
}

void cmdTone(void) {
  long freq, ms;

  if (wordCount != 3) {
    error("use: tone <frequency in Hz> <duration in ms>");
    return;
  }

  freq = toNumber(word[1]);
  ms = toNumber(word[2]);

  if (freq < 50 || freq > 5000) {
    error("frequency must be a number from 50 to 5000");
    return;
  }
  if (ms < 10 || ms > 5000) {
    error("duration must be a number from 10 to 5000");
    return;
  }

  if (verbose) {
    serialPrint("Playing ");
    serialPrintInt((int)freq);
    serialPrint(" Hz for ");
    serialPrintInt((int)ms);
    serialPrintln(" ms ...");
  }
  playTone((int)freq, (int)ms);
  info("Tone finished.");
}

void cmdHeater(void) {
  if (wordCount != 2) {
    error("use: heater <on|off>");
    return;
  }

  if (same(word[1], "on")) {
    setHeater(1);
    info("Heater enabled (blue LED D7 is on).");
  } else if (same(word[1], "off")) {
    setHeater(0);
    info("Heater disabled.");
  } else {
    error("state must be on or off");
  }
}

// special feature: blink an LED a number of times, then restore its state
void cmdBlink(void) {
  long count, period;
  char before;
  int i, t;

  if (wordCount != 4) {
    error("use: blink <d1..d7|d9> <count> <period in ms>");
    return;
  }
  if (same(word[1], "all")) {
    error("blink works with one LED only");
    return;
  }

  before = ledIsOn(word[1]);
  if (!setLed(word[1], before)) {          // also checks the LED name
    error("unknown LED (use d1..d7 or d9)");
    return;
  }

  count = toNumber(word[2]);
  period = toNumber(word[3]);
  if (count < 1 || count > 50) {
    error("count must be a number from 1 to 50");
    return;
  }
  if (period < 50 || period > 2000) {
    error("period must be a number from 50 to 2000");
    return;
  }

  if (verbose) {
    serialPrint("Blinking ");
    serialPrint(word[1]);
    serialPrint(" ");
    serialPrintInt((int)count);
    serialPrint(" times, period ");
    serialPrintInt((int)period);
    serialPrintln(" ms (any key stops) ...");
  }

  serialFlush();
  for (i = 0; i < count && !serialAvailable(); i++) {
    setLed(word[1], 1);                     // first half of the period: on
    for (t = 0; t < period / 2 && !serialAvailable(); t++) __delay_cycles(1000);
    setLed(word[1], 0);                     // second half: off
    for (t = 0; t < period / 2 && !serialAvailable(); t++) __delay_cycles(1000);
  }

  if (serialAvailable()) {
    serialFlush();                          // throw away the key
    info("Blinking stopped by key.");
  } else {
    info("Blinking finished.");
  }
  setLed(word[1], before);                  // old state back
}

// ---------------------------------------------------------------------------
// Parser: split the line into words, find -v, run the command
// ---------------------------------------------------------------------------
void runCommand(void) {
  char *p = line;
  char *w;

  wordCount = 0;
  verbose = 0;

  // split at spaces
  while (*p) {
    while (*p == ' ') p++;             // skip spaces
    if (*p == 0) break;
    w = p;
    while (*p && *p != ' ') p++;       // go to the end of the word
    if (*p) {
      *p = 0;
      p++;
    }

    if (w[0] == '-') {                 // option
      if (same(w, "-v")) {
        verbose = 1;
      } else {
        error("unknown option (only -v is allowed)");
        return;
      }
    } else {
      if (wordCount >= MAX_WORDS) {
        error("too many words");
        return;
      }
      word[wordCount++] = w;
    }
  }

  if (wordCount == 0) {
    if (verbose) error("-v alone is not a command");
    return;
  }

  if (same(word[0], "help")) cmdHelp();
  else if (same(word[0], "led")) cmdLed();
  else if (same(word[0], "enable")) cmdEnable(1);
  else if (same(word[0], "disable")) cmdEnable(0);
  else if (same(word[0], "button")) cmdButton();
  else if (same(word[0], "adc")) cmdAdc();
  else if (same(word[0], "tone")) cmdTone();
  else if (same(word[0], "heater")) cmdHeater();
  else if (same(word[0], "blink")) cmdBlink();
  else error("unknown command, type help");
}

void prompt(void) {
  serialPrint("> ");
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------
void main(void) {
  int c;

  initMSP();                           // 1 MHz, UART 9600 8N1
  serialEchoBack(0);                   // the main loop echoes by itself

  // P1: D5 output, PB5/PB6 inputs with pull-up
  P1DIR |= BIT0;
  P1OUT &= ~BIT0;
  P1DIR &= ~(BIT3 + BIT4);
  P1REN |= BIT3 + BIT4;
  P1OUT |= BIT3 + BIT4;

  // P3: D6, heater, D9, buzzer as outputs, all off
  P3DIR |= BIT2 + BIT4 + BIT5 + BIT6;
  P3OUT &= ~(BIT2 + BIT4 + BIT5 + BIT6);

  // P2: shift registers (P2.6/P2.7 are crystal pins by default)
  P2SEL &= ~(BIT6 + BIT7);
  P2SEL2 &= ~(BIT6 + BIT7);
  P2DIR |= BIT0 + BIT1 + BIT2 + BIT3 + BIT4 + BIT5 + BIT6;
  P2DIR &= ~BIT7;                      // QD(1) is an input
  P2OUT &= ~(BIT0 + BIT1 + BIT2 + BIT3 + BIT4 + BIT5 + BIT6);  // /CLR low
  P2OUT |= BIT5;                       // /CLR high again
  writeSrLeds();

  // ADC: P1.5 (NTC), P1.6 (LDR), P1.7 (pot) as analog inputs
  ADC10CTL0 = ADC10ON + ADC10SHT_2;
  ADC10AE0 |= BIT5 + BIT6 + BIT7;

  serialPrintln("MSP430 command line tool - type help");
  prompt();

  while (1) {
    if (serialAvailable()) {
      c = serialRead();

      if (c == '\r' || c == '\n') {            // Enter
        serialPrintln("");
        if (lineTooLong) {
          error("line too long");
        } else if (lineLen > 0) {
          line[lineLen] = 0;
          runCommand();
        }
        lineLen = 0;
        lineTooLong = 0;
        line[0] = 0;
        prompt();
      } else if (c == 8 || c == 127) {          // backspace
        if (lineLen > 0) {
          lineLen--;
          line[lineLen] = 0;
          serialPrint("\b \b");
        }
      } else if (c >= ' ' && c <= '~') {        // normal character
        if (c >= 'A' && c <= 'Z') c = c + 32;   // lower case
        if (lineLen < LINE_MAX) {
          line[lineLen++] = c;
          line[lineLen] = 0;
          serialWrite(c);                       // echo
        } else {
          lineTooLong = 1;
        }
      }
    }
  }
}
