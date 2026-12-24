/*
  Cute Face: a desk pet that asks for pets
  ESP32 + SH1106 OLED + MAX98357A speaker amp + one touch pin
  (same wiring as before)

  It asks for pets and you touch it : overjoyed. Hearts, hops, purring.
  It asks and you ignore it         : it remembers. Between rounds it mopes, and every
                                      ignored round it asks more desperately: pleading,
                                      then teary, then wailing, then bawling.
  Ignored once too often            : it breaks down and cries its heart out. A quick tap
                                      is not enough any more. Keep petting (and say sorry)
                                      until the heart at the top has filled up. Stop too
                                      soon and the tears come back.
  You touch it when it did not ask  : surprised 3 times, then cross, and crosser with
                                      every poke (a finger left resting on it counts as
                                      poke after poke). Keep going at top anger and it
                                      spins with rage, faster and faster. It only calms
                                      down, one step at a time, once you leave it alone.

  New in this version:
  Vibration motor : buzzes whenever it gets cross, harder at every anger level, and
                    rumbles non-stop (building up) while it spins with rage.
  MPU6500 gyro    : three ways to interact without touching the pad
                    - tilt it    : its eyes look downhill, as if it were a marble in a tray
                    - shake it   : counts as an uninvited poke (surprised, then angry...)
                    - lift and tilt it : the face leans along with it. Hold it tilted for a
                                   couple of seconds and it gets uneasy, then annoyed, then
                                   crosser, until you put it down.
                    - rock it    : gentle rocking counts as petting. It comforts it when it
                                   is sad, and keeps it purring when it is happy.

  Three ideas run the whole sketch:
  1. A face is just a list of numbers (see "struct Face").
  2. Changing expression means sliding every number from the old face to
     the new one over a few hundred milliseconds (see "morphTo").
  3. Sound plays on its own task, so the face keeps moving while it sings.
*/

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>
#include <ESP_I2S.h>
#include <math.h>

// ---------------- THE SHAPES OF THE DATA ----------------

// The kinds of sound the little synth can make.
enum Voice {
  REST,     // silence
  CHIRP,    // clean round beep
  WOBBLE,   // beep with a trembling pitch, like a robot warble
  BELL,     // plink that rings out, like a music box
  GROWL,    // buzzy rumble
  PURR      // soft fluttering hum
};

// One note. The pitch slides from fromHz to toHz while it plays.
struct Note {
  Voice    voice;
  uint16_t fromHz;
  uint16_t toHz;
  uint16_t ms;       // how long it lasts
  uint8_t  volume;   // 0 to 100
};

// One face. Every number can slide smoothly to the same number in another face.
struct Face {
  float eyeW;        // eye width
  float eyeH;        // eye height
  float eyeX;        // how far each eye sits from the middle of the screen
  float eyeY;        // how far down the screen the eyes sit
  float round;       // corner roundness of the eyes
  float pupil;       // pupil size (0 = no pupil)
  float shine;       // sparkle in the pupil (0 = none, 1 = normal, more = glistening)
  float lid;         // 0 to 1: upper lids droop, for a sulky or sleepy look
  float smile;       // 0 to 1: cheeks push up until the eyes are happy arches
  float brow;        // above 0 = cross brows, below 0 = worried, pleading brows
  float mouthY;      // how far down the screen the mouth sits
  float mouthW;      // mouth width
  float mouthBend;   // above 0 curves into a smile, below 0 into a pout
  float mouthCat;    // 0 = one curve, 1 = two little bumps (cat mouth, or a wobbly lip)
  float mouthOpen;   // 0 = closed, bigger = open (laughing, shouting or a round "o")
  float blush;       // cheek size (0 = none)
};
const int facePartCount = sizeof(Face) / sizeof(float);

// How a morph moves: SMOOTH glides, POP overshoots once, JELLY wobbles into place.
enum Ease { SMOOTH, POP, JELLY };

enum Mood {
  NORMAL,      // idling: blinking and glancing around
  WANTING,     // asking to be petted
  LOVED,       // being petted after asking: pure joy
  SURPRISED,   // touched without asking, the first three times
  ANGRY,       // touched without asking, again and again
  SULKING,     // the pout at the end of cooling off
  CRYING,      // ignored once too often: crying its heart out
  CONSOLED     // being petted and apologised to: slowly calming down
};

// A little heart that floats up the screen.
struct FloatingHeart {
  float x;
  float y;
  unsigned long born;
  bool alive;
};

// ---------------- PINS ----------------

// OLED
#define OLED_SDA 21
#define OLED_SCL 22

// Touch
#define TOUCH_PIN 13
int touchThreshold = 800;

// MAX98357A
#define I2S_BCLK 26
#define I2S_LRC  25
#define I2S_DIN  27

// Vibration motor: drive it through a transistor or MOSFET (never straight from the pin),
// with a diode across the motor. GPIO 32 -> 1k resistor -> NPN base / MOSFET gate.
#define VIBE_PIN 32

// MPU6500 shares the OLED's I2C wires (SDA 21, SCL 22). AD0 low = 0x68, AD0 high = 0x69.
#define MPU_ADDR 0x68

Adafruit_SH1106G display(128, 64, &Wire, -1);
I2SClass I2S;

// ---------------- KNOBS TO PLAY WITH ----------------

int masterVolume = 5000;                        // loudness of everything, 0 to 32767

// asking for pets
const unsigned long askEveryMinSeconds = 1 * 60;   // it asks again after a random wait between
const unsigned long askEveryMaxSeconds = 3 * 60;   // these two. For hourly, set both to 60 * 60
const unsigned long askTime      = 30000;       // ms it keeps asking before it gives up
const unsigned long askCallEvery = 4000;        // ms between its little calls while asking
const unsigned long lovedTime    = 3000;        // ms the joy lasts after the last pet

// being ignored
const int patience = 3;                         // ignored rounds it can take before it breaks down crying
const unsigned long cryTime   = 120000;         // ms it cries its heart out before it wears itself out and falls asleep, still sad
const unsigned long sorryTime = 2500;           // ms of petting it takes to make up for each ignored round

// being touched when it did not ask
const unsigned long debounceTime = 180;         // touches closer together than this count as one
const unsigned long holdStepTime = 1200;        // a finger left resting on it counts as another poke this often
const unsigned long resetDelay   = 2500;        // ms left alone before it starts to calm down
const unsigned long coolStepTime = 900;         // then it cools one anger level every this many ms
const unsigned long sulkTime     = 1800;        // the pout at the very end
const int maxAnger = 6;                         // how many levels of cross it can climb
const float spinTopSpeed = 4.0f;                // turns per second when it spins its fastest

// vibration motor
const int vibeFreq   = 5000;                    // PWM frequency in Hz
const int vibeMin    = 90;                      // weakest duty (0-255) that still gets the motor turning
const int vibeBase   = 100;                     // buzz strength at anger level 0...
const int vibeStep   = 25;                      // ...plus this much per anger level (level 6 is about full power)

// motion (MPU6500)
const float shakeG        = 0.8f;               // a jolt this far from 1 g counts as a shake
const float shakeDps      = 350.0f;             // or a twist this fast (degrees per second)
const unsigned long shakeCooldown = 700;        // ms before another shake can count
const float rockMinDps    = 15.0f;              // rocking is a slow, steady turn between these two speeds
const float rockMaxDps    = 150.0f;
const unsigned long rockAfter = 400;            // ms of steady rocking before it counts as petting
const float tiltDeadzone  = 0.10f;              // g of tilt it ignores
const float tiltLookX     = 14.0f;              // how far the eyes slide sideways per g of tilt
const float tiltLookY     = 8.0f;               // ...and up or down
// How the sensor is mounted. Axis 0 = X, 1 = Y, 2 = Z. Flip a sign (or change an axis) until
// tilting the pet to the right makes its eyes look right, and tilting forward makes them look down.
const float faceTiltMax   = 0.45f;              // the most the face leans (radians, about 26 degrees)
const float faceTiltSign  = 1.0f;               // set to -1 to make the face lean the other way
const float tiltHoldG     = 0.25f;              // a lean this big (about 15 degrees) while in a hand = "picked up and tilted"
const float handNoiseMin  = 2.0f;               // fidgeting that tells a hand from a desk (a desk is dead still)
const unsigned long tiltAnnoyAfter    = 2000;   // ms held tilted before it goes from uneasy to annoyed
const unsigned long tiltEscalateEvery = 2500;   // ms between each step crosser after that
const int   tiltAngerCap  = 3;                  // held tilted, it never gets crosser than this (poking can still go higher)
const int   tiltAxisX = 0;  const float tiltSignX =  1;
const int   tiltAxisY = 2;  const float tiltSignY = -1;
#define MOTION_DEBUG 0                          // set to 1 to watch the sensor numbers in the Serial Monitor

// ---------------- LITTLE HELPERS ----------------

int ri(float v) {      // round to the nearest pixel
  return (int)lroundf(v);
}

float clampf(float v, float lo, float hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

// Is it time yet? (written this way so it also survives millis() rolling over)
bool due(unsigned long now, unsigned long when) {
  return (long)(now - when) >= 0;
}

// ====================== SOUND ======================

// A sound is a short list of notes, read left to right:
//   { voice, start pitch (Hz), end pitch (Hz), length (ms), loudness 0-100 }
// Rising pitch sounds curious or happy, falling pitch sounds grumpy or sad.
// If a note starts on the exact pitch the one before it ended on (same voice),
// the two are played as one unbroken sound.
#define END_OF_SOUND { REST, 0, 0, 0, 0 }

const Note SND_HELLO[] = {
  { CHIRP,   780, 1050,  90, 70 },
  { REST,      0,    0,  45,  0 },
  { CHIRP,  1050, 1570, 140, 80 },
  END_OF_SOUND
};

// ---- asking for pets ----

const Note SND_ASK_1[] = {           // hopeful: "hm-hmm?"
  { CHIRP,   900, 1150, 100, 70 },
  { REST,      0,    0,  50,  0 },
  { CHIRP,  1150, 1750, 170, 80 },
  END_OF_SOUND
};

const Note SND_ASK_2[] = {           // insistent: "pet, pet, pleeease?"
  { CHIRP,  1100, 1400,  60, 85 },
  { REST,      0,    0,  45,  0 },
  { CHIRP,  1200, 1500,  60, 85 },
  { REST,      0,    0,  45,  0 },
  { WOBBLE, 1300, 2100, 240, 90 },
  END_OF_SOUND
};

const Note SND_ASK_3[] = {           // teary: a little whimper
  { WOBBLE, 1500, 1150, 200, 70 },
  { WOBBLE, 1150, 1300,  90, 70 },
  { WOBBLE, 1300,  850, 300, 65 },
  END_OF_SOUND
};

const Note SND_SIGH[] = {            // gives up
  { CHIRP,  1050,  620, 380, 50 },
  END_OF_SOUND
};

// ---- being petted ----

const Note SND_SQUEE[] = {           // the first pet: "squee!" and a sparkle
  { WOBBLE, 1300, 2600, 150, 100 },
  { REST,      0,    0,  30,   0 },
  { BELL,   1568, 1568,  60,  85 },
  { BELL,   2093, 2093,  60,  85 },
  { BELL,   2637, 2637,  60,  90 },
  { BELL,   3136, 3136, 260, 100 },
  END_OF_SOUND
};

const Note SND_YAY_1[] = {           // another pet: happy squeak
  { CHIRP,  1500, 2300,  70, 90 },
  { REST,      0,    0,  30,  0 },
  { CHIRP,  1800, 2800, 100, 95 },
  END_OF_SOUND
};

const Note SND_YAY_2[] = {           // another pet: three bright plinks
  { BELL,   2093, 2093,  70, 90 },
  { BELL,   2637, 2637,  70, 90 },
  { BELL,   3136, 3136, 180, 95 },
  END_OF_SOUND
};

const Note SND_PURR[] = {            // while your finger stays on it: breathe in, breathe out
  { PURR,    270,  300, 450, 70 },
  { PURR,    300,  265, 550, 70 },
  END_OF_SOUND
};

const Note SND_CONTENT[] = {         // after the pets: "mm-hmm"
  { CHIRP,  1200, 1500, 110, 50 },
  { CHIRP,  1500, 1050, 240, 50 },
  END_OF_SOUND
};

// ---- touched when it did not ask ----

const Note SND_OH[] = {              // surprise 1: "oh?"
  { CHIRP,   900, 1500, 110, 90 },
  END_OF_SOUND
};

const Note SND_OH_OH[] = {           // surprise 2: "oh! oh?"
  { CHIRP,  1000, 1500,  70, 90 },
  { REST,      0,    0,  35,  0 },
  { CHIRP,  1200, 1900, 110, 95 },
  END_OF_SOUND
};

const Note SND_WHOA[] = {            // surprise 3: "whoaaa!"
  { WOBBLE, 1000, 2200, 200, 100 },
  { WOBBLE, 2200, 1800, 100, 100 },
  END_OF_SOUND
};

const Note SND_PHEW[] = {            // calming down after a surprise
  { CHIRP,  1300,  900, 170, 55 },
  END_OF_SOUND
};

const Note SND_HMPH[] = {            // anger 1: "hmph"
  { GROWL,   420,  270, 190, 80 },
  END_OF_SOUND
};

const Note SND_GRR[] = {             // anger 2: "grr, grrr"
  { GROWL,   400,  290, 120, 90 },
  { REST,      0,    0,  50,  0 },
  { GROWL,   370,  240, 190, 90 },
  END_OF_SOUND
};

const Note SND_GRRAH[] = {           // anger 3: winds up, then a long "GRRRR"
  { GROWL,   260,  360, 140, 100 },
  { GROWL,   360,  190, 380, 100 },
  END_OF_SOUND
};

const Note SND_RAH[] = {             // anger 4: two barks
  { GROWL,   520,  300, 110, 100 },
  { REST,      0,    0,  40,   0 },
  { GROWL,   480,  250, 210, 100 },
  END_OF_SOUND
};

const Note SND_RAH_RAH[] = {         // anger 5: three barks, each lower
  { GROWL,   540,  320, 100, 100 },
  { REST,      0,    0,  35,   0 },
  { GROWL,   500,  280, 100, 100 },
  { REST,      0,    0,  35,   0 },
  { GROWL,   460,  200, 300, 100 },
  END_OF_SOUND
};

const Note SND_TANTRUM_1[] = {       // anger 6: winds up, roars, then stamps twice
  { GROWL,   280,  500, 130, 100 },
  { GROWL,   500,  200, 320, 100 },
  { REST,      0,    0,  40,   0 },
  { GROWL,   440,  230, 110, 100 },
  { REST,      0,    0,  30,   0 },
  { GROWL,   440,  180, 280, 100 },
  END_OF_SOUND
};

const Note SND_TANTRUM_2[] = {       // still poking at anger 6: "rah rah rah RAAAH"
  { GROWL,   520,  300,  90, 100 },
  { REST,      0,    0,  30,   0 },
  { GROWL,   540,  310,  90, 100 },
  { REST,      0,    0,  30,   0 },
  { GROWL,   560,  330,  90, 100 },
  { REST,      0,    0,  30,   0 },
  { GROWL,   300,  460, 120, 100 },
  { GROWL,   460,  170, 380, 100 },
  END_OF_SOUND
};

const Note SND_SPIN[] = {            // spinning with rage: a growl that winds up into a whirl
  { GROWL,   280,  560, 200, 100 },
  { WOBBLE,  900, 2300, 420, 100 },
  { WOBBLE, 2300, 1900, 120, 100 },
  END_OF_SOUND
};

const Note SND_DIZZY[] = {           // after the spin: "whoooa"
  { WOBBLE, 1400,  700, 500, 80 },
  { WOBBLE,  700,  900, 150, 70 },
  { WOBBLE,  900,  600, 300, 60 },
  END_OF_SOUND
};

const Note SND_HMF[] = {             // cooling off: one small grumble per step
  { GROWL,   300,  235, 120, 55 },
  END_OF_SOUND
};

const Note SND_POUT[] = {            // the last word: a pouty "hmph"
  { CHIRP,   750,  950,  90, 50 },
  { CHIRP,   950,  650, 190, 50 },
  END_OF_SOUND
};

const int sampleRate = 22050;
const int blockSize  = 128;

QueueHandle_t soundQueue = NULL;     // the next sound waiting to be played
float sineTable[1024];               // one cycle of a sine wave, worked out once

float tableSin(uint32_t phase) {
  return sineTable[phase >> 22];
}

bool newSoundWaiting() {
  return uxQueueMessagesWaiting(soundQueue) > 0;
}

// How long a sound lasts, in ms.
unsigned long soundLength(const Note *notes) {
  unsigned long ms = 0;
  for (int i = 0; notes[i].ms > 0; i++) ms += notes[i].ms;
  return ms;
}

// True when note b should carry straight on from note a with no gap.
bool joins(const Note &a, const Note &b) {
  return b.ms > 0 && a.voice == b.voice && a.voice != REST && a.voice != BELL &&
         a.toHz != 0 && a.toHz == b.fromHz;
}

// Plays one note. Returns false if a newer sound cut it short.
bool playNote(const Note &n, bool joinedToPrev, bool joinedToNext) {
  static uint32_t phase = 0;       // where the wave is in its cycle
  static uint32_t wobblePhase = 0; // slow wave used by WOBBLE, GROWL and PURR

  int16_t buffer[blockSize];

  long total = (long)sampleRate * n.ms / 1000;
  if (total <= 0) return true;

  bool silent = (n.voice == REST || n.fromHz == 0 || n.volume == 0);

  const float stepPerHz = 4294967296.0f / sampleRate;
  float freq  = silent ? 1.0f : (float)n.fromHz;
  float endHz = (n.toHz == 0) ? freq : (float)n.toHz;
  float glide = powf(endHz / freq, 1.0f / total);   // multiply by this every sample

  // fade in and out so notes never click
  long attack  = joinedToPrev ? 0 : (long)sampleRate * (n.voice == BELL ? 2 : 6) / 1000;
  long release = joinedToNext ? 0 : (long)sampleRate * 30 / 1000;
  if (attack  > total / 4) attack  = total / 4;
  if (release > total / 4) release = total / 4;

  float ring      = 1.0f;                           // BELL fades away as it rings
  float ringDecay = expf(-3.5f / total);

  float wobbleHz = 13.0f;                           // how fast the slow wave goes
  if (n.voice == GROWL) wobbleHz = 34.0f;
  if (n.voice == PURR)  wobbleHz = 26.0f;
  uint32_t wobbleStep = (uint32_t)(wobbleHz * stepPerHz);

  float peak = masterVolume * (n.volume / 100.0f);

  long pos = 0;
  while (pos < total) {
    int count = (total - pos < blockSize) ? (int)(total - pos) : blockSize;
    bool cut = newSoundWaiting();   // a newer sound wants to play: fade out fast

    for (int i = 0; i < count; i++, pos++) {
      float s = 0;

      if (!silent) {
        float wobble = tableSin(wobblePhase);
        wobblePhase += wobbleStep;

        float f = freq;
        if (n.voice == WOBBLE) f *= 1.0f + 0.06f * wobble;
        if (f > 10000) f = 10000;
        phase += (uint32_t)(f * stepPerHz);
        freq *= glide;

        if (n.voice == BELL) {
          s = 0.8f * tableSin(phase) + 0.2f * tableSin(phase * 3);
          s *= ring;
          ring *= ringDecay;
        } else if (n.voice == GROWL) {
          s = tableSin(phase) + tableSin(phase * 2) / 2 + tableSin(phase * 3) / 3 +
              tableSin(phase * 4) / 4 + tableSin(phase * 5) / 5;
          s *= 0.78f * (0.6f + 0.4f * wobble);
        } else if (n.voice == PURR) {
          s = tableSin(phase) + tableSin(phase * 2) / 2 + tableSin(phase * 3) / 3;
          s *= 0.6f * (0.5f + 0.5f * wobble);
        } else {
          s = 0.85f * tableSin(phase) + 0.15f * tableSin(phase * 2);
        }

        if (pos < attack)           s *= (float)pos / attack;
        if (total - pos <= release) s *= (float)(total - pos - 1) / release;
      }

      if (cut) s *= 1.0f - (float)(i + 1) / count;
      buffer[i] = (int16_t)clampf(s * peak, -32767, 32767);
    }

    I2S.write((uint8_t*)buffer, count * sizeof(int16_t));
    if (cut) return false;
  }
  return true;
}

void renderSound(const Note *notes) {
  for (int i = 0; notes[i].ms > 0; i++) {
    bool joinedToPrev = (i > 0) && joins(notes[i - 1], notes[i]);
    bool joinedToNext = joins(notes[i], notes[i + 1]);
    if (!playNote(notes[i], joinedToPrev, joinedToNext)) return;
  }

  // a moment of silence so the speaker ends cleanly
  int16_t quiet[blockSize];
  memset(quiet, 0, sizeof(quiet));
  for (int i = 0; i < 12 && !newSoundWaiting(); i++) {
    I2S.write((uint8_t*)quiet, sizeof(quiet));
  }
}

// Runs forever next to loop(). It waits for a sound, then plays it.
void audioTask(void *unused) {
  const Note *sound;
  for (;;) {
    if (xQueueReceive(soundQueue, &sound, portMAX_DELAY) == pdTRUE) {
      renderSound(sound);
    }
  }
}

// Call this from anywhere. It returns at once and the sound plays in the
// background. A new sound politely interrupts the one that is playing.
void playSound(const Note *sound) {
  xQueueOverwrite(soundQueue, &sound);
}

void setupSound() {
  for (int i = 0; i < 1024; i++) {
    sineTable[i] = sinf(TWO_PI * i / 1024.0f);
  }

  I2S.setPins(I2S_BCLK, I2S_LRC, I2S_DIN, -1, -1);

  I2S.begin(
    I2S_MODE_STD,
    sampleRate,
    I2S_DATA_BIT_WIDTH_16BIT,
    I2S_SLOT_MODE_MONO
  );

  soundQueue = xQueueCreate(1, sizeof(const Note *));
  xTaskCreatePinnedToCore(audioTask, "audio", 8192, NULL, 2, NULL, 0);
}

// ====================== FACES ======================

// Change these numbers and watch what happens. Each row is one expression.
//                            eyeW  eyeH  eyeX  eyeY  round  pupil  shine    lid  smile    brow  mouthY  mouthW   bend  cat  open  blush
const Face FACE_ASLEEP    = {   30,    3,   28,   30,     1,     0,     0,     0,     0,      0,     50,      8,     1,   0,    0,  0.6f };
const Face FACE_NORMAL    = {   30,   34,   28,   26,    13,     9,     1,     0,     0,      0,     49,     14,     3,   1,    0,  1.0f };
const Face FACE_PLEASE    = {   32,   36,   28,   27,    16, 11.5f, 1.15f,     0,     0, -0.22f,     51,     10,    -2,   1,    0,  1.2f };
const Face FACE_TEARY     = {   31,   33,   28,   28,    14,    11, 1.15f,     0,     0,  -0.6f,     52,     12, -2.5f,   1,    0,  0.9f };
const Face FACE_LOVED     = {   32,   22,   29,   26,    11,     0,     0,     0,     1,      0,     46,     16,     4,   0,    6,  1.5f };
const Face FACE_SURPRISED = {   31,   38,   29,   26,    15,     6,     1,     0,     0,      0,     54,      6,     0,   0, 3.5f,  0.7f };
const Face FACE_ANGRY     = {   30,   28,   27,   30,     9,     7,  0.5f,     0,     0,  0.45f,     51,     12, -2.5f,   0,    0,  0.8f };
const Face FACE_SULK      = {   30,   30,   28,   28,    12,     8,  0.6f, 0.45f,     0,  0.15f,     51,      7,    -2,   0,    0,  1.1f };
const Face FACE_DIZZY     = {   30,   30,   28,   27,    14,     5,  0.6f,     0,     0,      0,     51,     16,    -2,   1,    0,  1.2f };
const Face FACE_WAIL      = {   31,   32,   28,   26,    14,    11, 1.15f, 0.15f,     0, -0.75f,     49,     12,    -3,   0,    5,  1.0f };
const Face FACE_BAWL      = {   28,    5,   28,   25,     2,     0,     0,     0,     0,  -0.5f,     44,     18,    -3,   0,    8,  1.2f };

const int blushY = 50;     // how far down the screen the cheeks sit

Face face     = FACE_ASLEEP;    // what is on screen right now
Face faceFrom = FACE_ASLEEP;    // where the current morph started
Face faceTo   = FACE_ASLEEP;    // where the current morph is heading
unsigned long morphStart = 0;
unsigned long morphTime  = 1;
Ease morphEase = SMOOTH;

// ---------------- THE PET'S STATE ----------------

Mood mood = NORMAL;
unsigned long moodStart = 0;        // when the current mood began

int pokeCount  = 0;                 // uninvited touches so far (1 to 3 = surprised)
int angerLevel = 0;                 // 1 to maxAnger while cross
int askStage   = 0;                 // which third of an asking round it is in (0 to 2), or 3 once it has given up
int petCount   = 0;                 // pets received this time round
int neediness    = 0;               // rounds of asking it has been ignored in a row
int askIntensity = 0;               // how dramatic the current plea is: 0 hopeful ... 5 full outburst
int cryCalls     = 0;               // sobs so far in this crying fit
bool criedOut    = false;           // true once it has cried itself to sleep
float comfort       = 0;            // ms of petting received while being consoled
float comfortNeeded = 1;            // ms of petting it will take to be forgiven
int consoleStage    = 0;            // how upset it still looks: 3 sobbing ... 0 nearly smiling
unsigned long lastComfortTick = 0;
int tantrums   = 0;                 // tantrums thrown at the top anger level

bool wasTouched = false;
unsigned long lastTouch   = 0;      // when the last new touch began
unsigned long lastContact = 0;      // the last moment a finger was on the pad

unsigned long nextAsk   = 0;        // when it will next ask for pets
unsigned long nextCall  = 0;        // its next little call while asking
unsigned long nextCool  = 0;        // when it will next cool down one step
unsigned long nextHoldPoke = 0;     // when a resting finger next counts as a poke
unsigned long nextPurr  = 0;
unsigned long nextHeart = 0;

// vibration motor
uint8_t vibeStrength = 0;           // strength of the current buzz (0-255)
int vibeDuty = 0;                   // duty actually being sent to the motor right now (0-255)
unsigned long vibeUntil = 0;        // when the current buzz ends
unsigned long quietUntil = 0;       // the motor shakes the sensor too, so motion is ignored until this

// motion
bool  mpuOk = false;                // false if no sensor answered: the sketch then works as before
float accel[3]   = {0, 0, 1};       // smoothed acceleration in g
float accelRest[3] = {0, 0, 1};     // how it felt sitting still at start-up
float gyroMag    = 0;               // smoothed turning speed, degrees per second
bool  rocking    = false;           // being rocked gently right now
unsigned long rockSince = 0;        // when steady rocking began (0 = not rocking)
unsigned long lastRockMove = 0;
unsigned long lastShake = 0;
bool  tiltLooking = false;

// tilt (picked up and held at an angle)
float handNoise = 0;                // smoothed fidgeting: near 0 on a desk, higher in a hand
float tiltAmount = 0;               // how far it is leaning from its resting pose, in g
float tiltRollTarget = 0;           // how far the face wants to lean (radians)
float faceTilt = 0;                 // how far the face is leaning on screen right now (radians)
bool  heldTilted = false;           // true while it is in a hand and tilted
unsigned long heldSince = 0;
int   tiltStage = 0;                // 0 not held, 1 uneasy, 2 and up: annoyed
unsigned long nextTiltStep = 0;

// little extras layered on top of the face
float lookX = 0, lookY = 0;         // where the pupils are
float lookToX = 0, lookToY = 0;     // where the pupils want to be
bool blinking = false;
bool blinkedTwice = false;
unsigned long blinkStart = 0;
unsigned long nextBlink = 0;
unsigned long nextGlance = 0;

bool shaking = false;
unsigned long shakeStart = 0;
unsigned long shakeTime = 0;
float shakePower = 0;

bool hopping = false;
unsigned long hopStart = 0;

// spinning with rage, and the dizziness afterwards
bool  spinning     = false;         // true from the first spin until it has come to rest
bool  spinStopping = false;         // true while the spin is winding down
float spinAngle    = 0;             // how far round the face is turned right now (radians)
float spinSpeed    = 0;             // turns per second
float spinScale    = 1;             // the face shrinks a little while it spins, so it stays on screen
float spinFrom = 0, spinTo = 0;     // where the wind-down starts and ends
unsigned long spinStopStart = 0;
unsigned long spinTick = 0;
bool dizzy = false;
unsigned long dizzyUntil = 0;

bool startled = false;              // the little "!" dashes around the eyes
unsigned long startledStart = 0;
const unsigned long startledTime = 300;

const int heartCount = 6;
FloatingHeart hearts[heartCount];
const unsigned long heartLife = 1300;   // ms a heart floats before it fades
int heartSpot = 0;

unsigned long frameCount = 0;

// ---------------- MORPHING ----------------

// Turns "how far through the morph are we" (0 to 1) into "how far to move".
float easeCurve(Ease kind, float k) {
  if (k <= 0) return 0;
  if (k >= 1) return 1;

  if (kind == POP) {                 // shoots a bit past the target, then settles
    float u = k - 1;
    return 1 + 2.7f * u * u * u + 1.7f * u * u;
  }
  if (kind == JELLY) {               // wobbles into place like jelly
    return 1 - expf(-5.5f * k) * cosf(4 * PI * k);
  }
  return k * k * (3 - 2 * k);        // SMOOTH: gentle start, gentle stop
}

// Start sliding from whatever is on screen now to the target face.
void morphTo(const Face &target, unsigned long ms, Ease kind) {
  faceFrom   = face;
  faceTo     = target;
  morphStart = millis();
  morphTime  = ms;
  morphEase  = kind;
}

void updateFace(unsigned long now) {
  float k = (float)(now - morphStart) / (float)morphTime;
  if (k >= 1) {                      // the morph is over: land exactly on the target
    face = faceTo;
    return;
  }
  float e = easeCurve(morphEase, k);

  const float *a = (const float *)&faceFrom;
  const float *b = (const float *)&faceTo;
  float *c = (float *)&face;

  for (int i = 0; i < facePartCount; i++) {
    c[i] = a[i] + (b[i] - a[i]) * e;
  }
}

// A quick squash, so the next morph springs out of it.
void flinch() {
  face.eyeH *= 0.7f;
  face.eyeW *= 1.08f;
}

void startShake(float power, unsigned long ms) {
  shaking = true;
  shakeStart = millis();
  shakeTime = ms;
  shakePower = power;
}

void startHop(unsigned long now) {
  hopping = true;
  hopStart = now;
}

void lookAt(float x, float y) {
  lookToX = x;
  lookToY = y;
}

// ---------------- HEARTS ----------------

// Tiny pictures, one bit per pixel.
const uint8_t heartSmall[] PROGMEM = {        // 7 x 6
  0b01101100,
  0b11111110,
  0b11111110,
  0b01111100,
  0b00111000,
  0b00010000
};

const uint8_t heartSmallEmpty[] PROGMEM = {   // 7 x 6
  0b01101100,
  0b10010010,
  0b10000010,
  0b01000100,
  0b00101000,
  0b00010000
};

const uint8_t heartBig[] PROGMEM = {          // 9 x 8
  0b01100011, 0b00000000,
  0b11110111, 0b10000000,
  0b11111111, 0b10000000,
  0b11111111, 0b10000000,
  0b01111111, 0b00000000,
  0b00111110, 0b00000000,
  0b00011100, 0b00000000,
  0b00001000, 0b00000000
};

const uint8_t heartBigEmpty[] PROGMEM = {     // 9 x 8
  0b01100011, 0b00000000,
  0b10010100, 0b10000000,
  0b10001000, 0b10000000,
  0b10000000, 0b10000000,
  0b01000001, 0b00000000,
  0b00100010, 0b00000000,
  0b00010100, 0b00000000,
  0b00001000, 0b00000000
};

const uint8_t heartBroken[] PROGMEM = {       // 9 x 8
  0b01100011, 0b00000000,
  0b11110111, 0b10000000,
  0b11101111, 0b10000000,
  0b11110111, 0b10000000,
  0b01111011, 0b00000000,
  0b00110110, 0b00000000,
  0b00010100, 0b00000000,
  0b00001000, 0b00000000
};

const uint8_t heartMeterFull[] PROGMEM = {    // 13 x 11
  0b00111000, 0b11100000,
  0b01111101, 0b11110000,
  0b11111111, 0b11111000,
  0b11111111, 0b11111000,
  0b11111111, 0b11111000,
  0b01111111, 0b11110000,
  0b00111111, 0b11100000,
  0b00011111, 0b11000000,
  0b00001111, 0b10000000,
  0b00000111, 0b00000000,
  0b00000010, 0b00000000
};

const uint8_t heartMeterEmpty[] PROGMEM = {   // 13 x 11
  0b00111000, 0b11100000,
  0b01000101, 0b00010000,
  0b10000010, 0b00001000,
  0b10000000, 0b00001000,
  0b10000000, 0b00001000,
  0b01000000, 0b00010000,
  0b00100000, 0b00100000,
  0b00010000, 0b01000000,
  0b00001000, 0b10000000,
  0b00000101, 0b00000000,
  0b00000010, 0b00000000
};

void spawnHeart(float x, float y) {
  for (int i = 0; i < heartCount; i++) {
    if (!hearts[i].alive) {
      hearts[i].x = x;
      hearts[i].y = y;
      hearts[i].born = millis();
      hearts[i].alive = true;
      return;
    }
  }
}

// Hearts take turns rising from the left, the right and the middle.
void spawnNextHeart() {
  if (heartSpot == 0)      spawnHeart(10, 42);
  else if (heartSpot == 1) spawnHeart(118, 44);
  else                     spawnHeart(64, 30);
  heartSpot = (heartSpot + 1) % 3;
}

void drawHearts(unsigned long now) {
  for (int i = 0; i < heartCount; i++) {
    if (!hearts[i].alive) continue;

    unsigned long age = now - hearts[i].born;
    if (age > heartLife) {
      hearts[i].alive = false;
      continue;
    }

    float x = hearts[i].x + 2 * sinf(age / 150.0f + i);   // sways a little
    float y = hearts[i].y - age * 0.03f;                  // floats up

    if (age < heartLife * 7 / 10) {
      display.drawBitmap(ri(x) - 4, ri(y) - 4, heartBig, 9, 8, SH110X_WHITE);
    } else {                                              // shrinks before it goes
      display.drawBitmap(ri(x) - 3, ri(y) - 3, heartSmall, 7, 6, SH110X_WHITE);
    }
  }
}

// ---------------- DRAWING ----------------

void drawEye(float cx, float cy, int side, float blink) {
  // side: -1 is the eye on the left of the screen, +1 the one on the right
  float w = fmaxf(face.eyeW, 4);
  float h = fmaxf(face.eyeH, 2);
  int iw = ri(w);
  int ih = ri(h);
  int x0 = ri(cx - w / 2);
  int y0 = ri(cy - h / 2);
  int r  = ri(fmaxf(face.round, 0));

  display.fillRoundRect(x0, y0, iw, ih, r, SH110X_WHITE);

  // pupil with two sparkles
  float p = fminf(face.pupil, fminf(w, h) / 2 - 2);
  if (p >= 1.5f && blink < 0.6f) {
    float roomX = fmaxf(w / 2 - p - 2, 0);
    float roomY = fmaxf(h / 2 - p - 2, 0);
    float px = cx + clampf(lookX, -roomX, roomX);
    float py = cy + clampf(lookY, -roomY, roomY) + clampf(face.brow, 0, 1) * 2;

    display.fillCircle(ri(px), ri(py), ri(p), SH110X_BLACK);

    // the big sparkle sits up and to the left, always inside the pupil
    float sparkle = p * 0.36f * face.shine;
    if (sparkle >= 0.8f) {
      int size  = ri(sparkle);
      float out = fminf(p * 0.567f, p - size - 1);
      display.fillCircle(ri(px - out * 0.67f), ri(py - out * 0.74f), size, SH110X_WHITE);
    }
    // the small one sits down and to the right
    if (p >= 6 && face.shine > 1.05f) {            // glistening: it shimmers
      int shimmer = ((frameCount / 9) & 1) ? 2 : 1;
      display.fillCircle(ri(px + p * 0.4f), ri(py + p * 0.38f), shimmer, SH110X_WHITE);
    } else if (p >= 6 && face.shine > 0.7f) {
      display.fillRect(ri(px + p * 0.4f), ri(py + p * 0.35f), 2, 2, SH110X_WHITE);
    }
  }

  // eyelids: "lid" is a sulky droop from the top, "blink" closes them all the way
  float open = fmaxf(h * (1 - blink), 2);
  int shut   = ih - ri(open);
  int top    = ri(shut * 0.65f);
  int bottom = shut - top;
  int droop  = ri(h * 0.7f * clampf(face.lid, 0, 1));
  if (droop > top) top = droop;
  if (top + bottom > ih - 2) top = ih - 2 - bottom;
  if (top > 0)    display.fillRect(x0, y0, iw, top, SH110X_BLACK);
  if (bottom > 0) display.fillRect(x0, y0 + ih - bottom, iw, bottom, SH110X_BLACK);

  // smiling: a round cheek pushes up from below and leaves a happy arch
  float smile = clampf(face.smile, 0, 1);
  if (smile > 0.02f) {
    float cheek   = w * 0.62f;
    float fromTop = (ih + 1) + (5 - (ih + 1)) * smile;
    display.fillCircle(ri(cx), ri(y0 + fromTop + cheek), ri(cheek), SH110X_BLACK);
  }

  float brow = clampf(face.brow, -1, 1);
  int outer = (side < 0) ? x0 - 3 : x0 + iw + 2;
  int inner = (side < 0) ? x0 + iw + 2 : x0 - 3;

  if (brow > 0.02f) {
    // cross: a slanted brow cuts the top of the eye, lowest toward the nose
    int drop = ri(brow * h * 0.6f);
    display.fillTriangle(outer, y0, inner, y0, inner, y0 + drop, SH110X_BLACK);

    // the brow grows outward from the nose as the frown deepens
    float grown = clampf(brow / 0.4f, 0, 1);
    int browX = inner + ri((outer - inner) * grown);
    int browY = y0 + drop - ri(drop * grown);
    if (grown > 0.3f) {
      for (int t = 2; t <= 4; t++) {
        display.drawLine(browX, browY - t, inner, y0 + drop - t, SH110X_WHITE);
      }
    }
  } else if (brow < -0.02f) {
    // pleading: the outer corner droops and a small brow lifts toward the nose
    float worry = -brow;
    int drop = ri(worry * h * 0.45f);
    display.fillTriangle(inner, y0, outer, y0, outer, y0 + drop, SH110X_BLACK);

    if (worry > 0.15f) {
      int lift  = ri(1 + worry * 5);
      int fromX = ri(cx) + side * 3;
      int toX   = ri(cx) - side * ri(w / 2 - 1);
      for (int t = 0; t <= 1; t++) {
        display.drawLine(fromX, y0 - 3 + t, toX, y0 - 3 - lift + t, SH110X_WHITE);
      }
    }
  }
}

void drawMouth(float cx, float cy) {
  int mx = ri(cx);
  int my = ri(cy);
  int half = ri(fmaxf(face.mouthW, 2) / 2);

  if (face.mouthOpen >= 1.5f) {
    int depth = ri(face.mouthOpen);

    if (face.mouthBend > 1.5f) {             // laughing: flat on top, round below
      for (int dy = 0; dy <= depth; dy++) {
        float k = (float)dy / depth;
        int reach = ri(half * sqrtf(1 - k * k));
        display.drawFastHLine(mx - reach, my + dy, reach * 2 + 1, SH110X_WHITE);
      }
    } else if (face.mouthBend < -1.5f) {     // shouting: round on top, flat below, dark inside
      for (int dy = 0; dy <= depth; dy++) {
        float k = (float)(depth - dy) / depth;
        int reach = ri(half * sqrtf(1 - k * k));
        display.drawFastHLine(mx - reach, my + dy, reach * 2 + 1, SH110X_WHITE);
        if (dy >= 2 && dy < depth && reach > 2) {
          float kIn = (float)(depth - dy) / (depth - 2);
          int inside = ri((half - 2) * sqrtf(1 - kIn * kIn));
          if (inside > 0) display.drawFastHLine(mx - inside, my + dy, inside * 2 + 1, SH110X_BLACK);
        }
      }
    } else {                                 // a round "o"
      display.fillCircle(mx, my, depth, SH110X_WHITE);
      if (depth >= 2) display.fillCircle(mx, my, depth - 2, SH110X_BLACK);
    }
    return;
  }

  float cat = clampf(face.mouthCat, 0, 1);
  int lastX = 0, lastY = 0;

  for (int x = -half; x <= half; x++) {
    float u = (float)x / half;               // -1 at one corner, +1 at the other
    float oneCurve = 1 - u * u;
    float twoBumps = sqrtf(fabsf(sinf(PI * u)));
    float y = face.mouthBend * (oneCurve + (twoBumps - oneCurve) * cat);

    int X = mx + x;
    int Y = ri(cy + y);
    if (x > -half) {
      display.drawLine(lastX, lastY, X, Y, SH110X_WHITE);
      display.drawLine(lastX, lastY + 1, X, Y + 1, SH110X_WHITE);
    }
    lastX = X;
    lastY = Y;
  }
}

// Rosy cheeks: an oval drawn with every other pixel, so it reads as soft grey.
void drawBlush(float cx, float cy, float amount) {
  if (amount < 0.2f) return;
  float rx = 7 * amount;
  float ry = 3 * amount;

  for (int y = -ri(ry); y <= ri(ry); y++) {
    for (int x = -ri(rx); x <= ri(rx); x++) {
      bool insideOval = (x * x) / (rx * rx) + (y * y) / (ry * ry) <= 1.0f;
      if (insideOval && ((x + y) & 1) == 0) {
        display.drawPixel(ri(cx) + x, ri(cy) + y, SH110X_WHITE);
      }
    }
  }
}

// Three little dashes that fly outward from each eye when it gets a fright.
void drawStartledDashes(float cx, float cy, int side, float k) {
  float startR = face.eyeW / 2 + 7 + 6 * k;
  float length = 5 * (1 - k) + 1;

  for (int i = 0; i < 3; i++) {
    float angle = (180 + i * 25) * DEG_TO_RAD;
    float dx = cosf(angle) * -side;          // mirrored for the other eye
    float dy = sinf(angle);
    display.drawLine(ri(cx + dx * startR), ri(cy + dy * startR),
                     ri(cx + dx * (startR + length)), ri(cy + dy * (startR + length)),
                     SH110X_WHITE);
  }
}

// The comic book "I am cross" mark: four corners around a plus shaped gap.
void drawAngerMark(int cx, int cy, int size) {
  for (int sx = -1; sx <= 1; sx += 2) {
    for (int sy = -1; sy <= 1; sy += 2) {
      int x = cx + sx * 2;
      int y = cy + sy * 2;
      display.drawLine(x, y, x + sx * size, y, SH110X_WHITE);
      display.drawLine(x, y, x, y + sy * size, SH110X_WHITE);
    }
  }
}

void drawTear(int x, int y) {
  display.fillCircle(x, y, 2, SH110X_WHITE);
  display.drawPixel(x, y - 3, SH110X_WHITE);
}

// A little "z" for when it is asleep.
void drawZ(int x, int y, int size) {
  display.drawLine(x, y, x + size, y, SH110X_WHITE);
  display.drawLine(x + size, y, x, y + size, SH110X_WHITE);
  display.drawLine(x, y + size, x + size, y + size, SH110X_WHITE);
}

// Turns the whole finished picture around the middle of the screen, and shrinks it by "scale".
// Used for the rage spin and for the dizzy wobble after it.
void spinFrame(float angle, float scale) {
  static uint8_t copy[128 * 64 / 8];
  memset(copy, 0, sizeof(copy));

  for (int y = 0; y < 64; y++) {
    for (int x = 0; x < 128; x++) {
      if (display.getPixel(x, y)) copy[(y * 128 + x) >> 3] |= (1 << (x & 7));
    }
  }

  display.clearDisplay();

  // for every pixel of the new picture, work out which pixel of the old one lands there
  float c = cosf(angle) / scale;
  float sn = sinf(angle) / scale;

  for (int y = 0; y < 64; y++) {
    float dy = y - 31.5f;
    float fromX = 63.5f - 63.5f * c + dy * sn;
    float fromY = 31.5f + 63.5f * sn + dy * c;

    for (int x = 0; x < 128; x++) {
      if (fromX >= -0.5f && fromY >= -0.5f) {
        int sx = (int)(fromX + 0.5f);
        int sy = (int)(fromY + 0.5f);
        if (sx < 128 && sy < 64 && (copy[(sy * 128 + sx) >> 3] & (1 << (sx & 7)))) {
          display.drawPixel(x, y, SH110X_WHITE);
        }
      }
      fromX += c;
      fromY -= sn;
    }
  }
}

float shakeOffset(unsigned long now) {
  float x = 0;

  if (shaking) {
    unsigned long t = now - shakeStart;
    if (t >= shakeTime) {
      shaking = false;
    } else {
      float fade = 1.0f - (float)t / shakeTime;
      x = shakePower * fade * ((frameCount & 1) ? 1 : -1);
    }
  }

  // the crosser it is, the more it trembles with rage
  if (mood == ANGRY && angerLevel >= 3) {
    float tremble = (angerLevel >= 5) ? 1.6f : 0.6f;
    x += ((frameCount >> 1) & 1) ? tremble : -tremble;
  }

  // while it is being stroked it sways happily
  if (mood == LOVED && (wasTouched || rocking)) {
    x += 1.6f * sinf(now / 130.0f);
  }
  return x;
}

float hopOffset(unsigned long now) {
  if (!hopping) return 0;
  unsigned long t = now - hopStart;
  if (t >= 560) {
    hopping = false;
    return 0;
  }
  return -4.0f * fabsf(sinf(PI * t / 280.0f));   // two little hops
}

float blinkAmount(unsigned long now) {
  if (!blinking) return 0;
  unsigned long t = now - blinkStart;
  if (t < 70)  return t / 70.0f;                 // closing
  if (t < 120) return 1;                         // shut
  if (t < 240) return 1 - (t - 120) / 120.0f;    // opening
  blinking = false;
  return 0;
}

void drawFace(unsigned long now) {
  frameCount++;
  display.clearDisplay();

  // pupils glide toward where they want to look
  lookX += (lookToX - lookX) * 0.45f;
  lookY += (lookToY - lookY) * 0.45f;

  float dx = shakeOffset(now);
  float dy = hopOffset(now);
  float blink = blinkAmount(now);

  for (int side = -1; side <= 1; side += 2) {
    drawEye(64 + side * face.eyeX + dx, face.eyeY + dy, side, blink);
  }

  drawMouth(64 + dx, face.mouthY + dy);

  for (int side = -1; side <= 1; side += 2) {
    drawBlush(64 + side * (face.eyeX + 9) + dx, blushY + dy, face.blush);
  }

  if (startled) {
    unsigned long t = now - startledStart;
    if (t >= startledTime) {
      startled = false;
    } else {
      for (int side = -1; side <= 1; side += 2) {
        drawStartledDashes(64 + side * face.eyeX + dx, face.eyeY + dy, side, (float)t / startledTime);
      }
    }
  }

  // cross marks: more of them, and a faster throb, the crosser it gets
  if (mood == ANGRY && angerLevel >= 2) {
    int throb = (angerLevel >= 3 && ((now / (angerLevel >= 5 ? 90 : 160)) & 1)) ? 1 : 0;
    drawAngerMark(64 + ri(dx), 8, 4 + throb);
    if (angerLevel >= 4) drawAngerMark(110 + ri(dx), 7, 3 + (1 - throb));
    if (angerLevel >= 6) drawAngerMark(18 + ri(dx), 7, 3 + throb);
  }

  // ---- the heart at the top says how things stand ----
  if (mood == WANTING && askStage <= 2) {
    // asking for pets: an empty heart that beats, waiting to be filled.
    // Once it is properly upset, the heart breaks instead.
    bool beat = (now / (askIntensity == 1 ? 250 : 450)) & 1;

    if (askIntensity >= 3) {
      int jitter = ((now / 120) & 1) ? 1 : 0;        // the broken heart trembles
      display.drawBitmap(60 + jitter, 0, heartBroken, 9, 8, SH110X_WHITE);
    } else if (beat && askIntensity < 2) {
      display.drawBitmap(60, 0, heartBigEmpty, 9, 8, SH110X_WHITE);
    } else {
      display.drawBitmap(61, 1, heartSmallEmpty, 7, 6, SH110X_WHITE);
    }
  } else if (mood == CRYING && !criedOut) {
    int jitter = ((now / 120) & 1) ? 1 : 0;
    display.drawBitmap(60 + jitter, 0, heartBroken, 9, 8, SH110X_WHITE);
  } else if (mood == CONSOLED) {
    // being consoled: the heart fills from the bottom while you keep petting
    float filled  = clampf(comfort / comfortNeeded, 0, 1);
    int emptyRows = 11 - ri(11 * filled);
    display.drawBitmap(58, 0, heartMeterFull, 13, 11, SH110X_WHITE);
    if (emptyRows > 0) display.fillRect(58, 0, 13, emptyRows, SH110X_BLACK);
    display.drawBitmap(58, 0, heartMeterEmpty, 13, 11, SH110X_WHITE);
  }

  // ---- tears: from a single drop to a flood ----
  int tears = 0;   // 0 none, 1 one welling tear, 2 falling drops, 3 streams, 4 streams and flying drops

  if (mood == WANTING) {
    if (askStage == 3)          tears = (askIntensity >= 2) ? 1 : 0;
    else if (askIntensity >= 5) tears = 4;
    else if (askIntensity == 4) tears = 3;
    else if (askIntensity == 3) tears = 2;
    else if (askIntensity == 2) tears = 1;
  } else if (mood == CRYING) {
    if (criedOut)               tears = 1;
    else                        tears = (askIntensity >= 5) ? 4 : 3;
  } else if (mood == CONSOLED) {
    if (consoleStage >= 3)      tears = 3;
    else if (consoleStage == 2) tears = 2;
    else                        tears = 1;
  }

  if (tears > 0) {
    float leftEye  = 64 - face.eyeX + dx;
    float rightEye = 64 + face.eyeX + dx;
    float under    = face.eyeY + face.eyeH / 2 + dy;   // just below the eyes

    if (tears == 1) {
      // one tear wells up under an eye
      int wobble = (now / 300) & 1;
      drawTear(ri(leftEye + 9), ri(under + 4 + wobble));

    } else if (tears == 2) {
      // drops fall from one eye, then the other
      unsigned long t = now % 900;
      float fall = (float)(t % 450) / 450;
      float x = (t < 450) ? leftEye + 7 : rightEye - 7;
      drawTear(ri(x), ri(under + 4 + fall * (60 - under)));

    } else {
      // streams pour down from both eyes
      for (int y = ri(under) + 2; y < 64; y++) {
        if (((y - (int)(now / 40)) & 7) == 0) continue;   // gaps that run downward make it flow
        display.drawFastHLine(ri(leftEye) - 1, y, 3, SH110X_WHITE);
        display.drawFastHLine(ri(rightEye) - 1, y, 3, SH110X_WHITE);
      }

      if (tears == 4) {
        // a full outburst: tears fly off sideways too
        float k  = (float)(now % 500) / 500;
        float fx = 14 + 16 * k;
        float fy = -8 * k + 22 * k * k;
        drawTear(ri(leftEye - fx), ri(face.eyeY + dy + fy));
        drawTear(ri(rightEye + fx), ri(face.eyeY + dy + fy));
      }
    }
  }

  // cried itself to sleep: little z's drift up and away
  if (mood == CRYING && criedOut) {
    int drift = (now / 400) % 4;
    drawZ(100 + drift, 18 - drift * 2, 3);
    drawZ(110 + drift * 2, 9 - drift, 5);
  }

  drawHearts(now);

  // rage spin, and the dizzy rocking after it: turn the finished picture round the middle
  // the face also leans smoothly along with the pet when it is tilted (shrinking a touch so it stays on screen)
  faceTilt += (tiltRollTarget - faceTilt) * 0.18f;
  if (tiltRollTarget == 0 && fabsf(faceTilt) < 0.005f) faceTilt = 0;

  spinScale += ((spinning ? 0.66f : 1.0f - 0.2f * fabsf(faceTilt) / faceTiltMax) - spinScale) * 0.3f;
  float turn = spinning ? spinAngle : faceTilt;
  if (dizzy) turn = faceTilt + 0.2f * sinf(now / 170.0f);
  if (turn != 0 || spinScale < 0.99f) spinFrame(turn, spinScale);

  display.display();
}

// ====================== VIBRATION AND MOTION ======================

void setupVibe() {
  ledcAttach(VIBE_PIN, vibeFreq, 8);     // ESP32 Arduino core 3.x
  ledcWrite(VIBE_PIN, 0);
}

// Ask for a buzz. Strength 0-255, length in ms. A stronger buzz wins over a weaker one.
void buzz(int strength, unsigned long ms) {
  unsigned long now = millis();
  strength = constrain(strength, 0, 255);
  if (due(now, vibeUntil) || strength >= vibeStrength) {
    vibeStrength = strength;
    vibeUntil = now + ms;
  }
}

// Runs every loop: works out how hard the motor should turn right now.
void updateVibe(unsigned long now) {
  float target = 0;

  if (!due(now, vibeUntil)) target = vibeStrength;

  if (spinning) {
    // raging in circles: a constant rumble that builds with the spin and fades as it winds down
    float rumble = 130 + 125 * clampf(spinSpeed / spinTopSpeed, 0, 1);
    if (spinStopping) rumble *= clampf(1 - (now - spinStopStart) / 1500.0f, 0, 1);
    if (rumble > target) target = rumble;
  }

  if (target > 0 && target < vibeMin) target = vibeMin;
  ledcWrite(VIBE_PIN, (int)target);
  vibeDuty = (int)target;

  // the motor shakes the whole pet, so the sensor must not mistake that for a person
  if (target > 0) quietUntil = now + 400;
}

// ---- MPU6500 (read straight from its registers, no library needed) ----

void mpuWrite(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  Wire.write(value);
  Wire.endTransmission();
}

int16_t mpuWord() {
  int16_t hi = Wire.read();
  return (hi << 8) | Wire.read();
}

// Reads one sample. Returns false if the sensor did not answer.
bool mpuRead(float &ax, float &ay, float &az, float &gx, float &gy, float &gz) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x3B);                                   // first of the 14 data bytes
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)MPU_ADDR, (size_t)14) != 14) return false;

  ax = mpuWord() / 8192.0f;                           // +-4 g range
  ay = mpuWord() / 8192.0f;
  az = mpuWord() / 8192.0f;
  mpuWord();                                          // temperature, not needed
  gx = mpuWord() / 65.5f;                             // +-500 degrees per second range
  gy = mpuWord() / 65.5f;
  gz = mpuWord() / 65.5f;
  return true;
}

void setupMotion() {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x75);                                   // WHO_AM_I
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom((uint8_t)MPU_ADDR, (size_t)1) != 1) {
    Serial.println("MPU6500 not found: check wiring and the address. Carrying on without it.");
    return;
  }
  uint8_t who = Wire.read();
  Serial.printf("MPU found, WHO_AM_I = 0x%02X (0x70 is a genuine MPU6500)\n", who);

  mpuWrite(0x6B, 0x00);       // wake up
  delay(50);
  mpuWrite(0x1A, 0x03);       // gentle low-pass filter (about 40 Hz)
  mpuWrite(0x1B, 0x08);       // gyro +-500 deg/s
  mpuWrite(0x1C, 0x08);       // accelerometer +-4 g
  delay(50);

  // learn what "sitting still in its normal pose" feels like (so tilt is measured from there)
  float sum[3] = {0, 0, 0};
  int got = 0;
  for (int i = 0; i < 25; i++) {
    float ax, ay, az, gx, gy, gz;
    if (mpuRead(ax, ay, az, gx, gy, gz)) { sum[0] += ax; sum[1] += ay; sum[2] += az; got++; }
    delay(8);
  }
  if (got == 0) return;
  for (int i = 0; i < 3; i++) { accelRest[i] = sum[i] / got; accel[i] = accelRest[i]; }
  mpuOk = true;
}

// Runs every loop: reads the sensor and works out shaking, rocking and tilt.
// Returns true if a shake just happened.
bool updateMotion(unsigned long now) {
  if (!mpuOk) return false;

  float ax, ay, az, gx, gy, gz;
  if (!mpuRead(ax, ay, az, gx, gy, gz)) return false;

  float a[3] = { ax, ay, az };
  for (int i = 0; i < 3; i++) accel[i] += 0.25f * (a[i] - accel[i]);

  float spin = sqrtf(gx * gx + gy * gy + gz * gz);
  gyroMag += 0.25f * (spin - gyroMag);
  float jolt = fabsf(sqrtf(ax * ax + ay * ay + az * az) - 1.0f);

  if (due(now, quietUntil)) handNoise += 0.1f * ((spin + 100 * jolt) - handNoise);

#if MOTION_DEBUG
  static unsigned long lastPrint = 0;
  if (now - lastPrint > 150) {
    lastPrint = now;
    Serial.printf("jolt %.2f g  spin %.0f dps (smooth %.0f)  rocking %d\n", jolt, spin, gyroMag, rocking);
  }
#endif

  // while the motor runs the sensor feels it: ignore everything until it has settled
  if (!due(now, quietUntil)) {
    rockSince = 0;
    rocking = false;
    return false;
  }

  // shaking: a hard jolt or a fast twist
  bool shook = false;
  if ((jolt > shakeG || spin > shakeDps) && due(now, lastShake + shakeCooldown)) {
    lastShake = now;
    rockSince = 0;
    rocking = false;
    shook = true;
  }

  // rocking: a slow steady turn, kept up for a moment
  if (!shook) {
    bool gentle = gyroMag > rockMinDps && gyroMag < rockMaxDps && jolt < shakeG;
    if (gentle) {
      lastRockMove = now;
      if (rockSince == 0) rockSince = now;
    } else if (now - lastRockMove > 700) {
      rockSince = 0;
    }
    rocking = (rockSince != 0 && now - rockSince > rockAfter);
  }

  return shook;
}

// How far it is tilted from its normal pose, as eye movement: { sideways, up or down }.
// Returns false while it is level enough to ignore.
bool tiltEyes(float &lx, float &ly) {
  float dx = tiltSignX * (accel[tiltAxisX] - accelRest[tiltAxisX]);
  float dy = tiltSignY * (accel[tiltAxisY] - accelRest[tiltAxisY]);
  if (fabsf(dx) < tiltDeadzone && fabsf(dy) < tiltDeadzone) return false;
  lx = clampf(dx * tiltLookX, -6, 6);
  ly = clampf(dy * tiltLookY, -3, 3);
  return true;
}

// Runs every loop: works out how far it leans, where the face should lean to, and whether
// it is being held tilted in a hand.
void updateTilt(unsigned long now) {
  if (!mpuOk) return;

  float dx = tiltSignX * (accel[tiltAxisX] - accelRest[tiltAxisX]);
  float dy = tiltSignY * (accel[tiltAxisY] - accelRest[tiltAxisY]);
  tiltAmount = sqrtf(dx * dx + dy * dy);

  // the face leans along with the pet (the lean grows from nothing past the dead zone, so it never jumps)
  float lean = fmaxf(0, fabsf(dx) - tiltDeadzone);
  float roll = asinf(clampf(lean, 0, 1)) * (dx < 0 ? -1 : 1) * faceTiltSign;
  tiltRollTarget = clampf(roll, -faceTiltMax, faceTiltMax);

  // while the motor runs the sensor feels it, so keep the last answer
  if (!due(now, quietUntil)) return;

  // picked up and tilted: leaning, fidgeting like a hand (not a desk), and not just being rocked
  bool leaning = tiltAmount > (heldTilted ? tiltHoldG * 0.6f : tiltHoldG);
  bool inHand  = handNoise > (heldTilted ? handNoiseMin * 0.5f : handNoiseMin);
  bool held    = leaning && inHand && !rocking;

  if (held && !heldTilted) heldSince = now;
  heldTilted = held;
}

// ====================== BEHAVIOUR ======================

void setMood(Mood newMood, unsigned long now) {
  mood = newMood;
  moodStart = now;

  if (newMood != ANGRY) {          // only rage makes it spin
    spinning = false;
    spinStopping = false;
    spinAngle = 0;
    dizzy = false;
  }
}

// When it will next ask for pets: a random wait, so it never feels like clockwork.
unsigned long nextAskTime(unsigned long now) {
  long seconds = random(askEveryMinSeconds, askEveryMaxSeconds + 1);
  return now + (unsigned long)seconds * 1000UL;
}

// How it looks while idling. Being ignored shows: first the smile goes, then the eyes droop.
Face idleFace() {
  Face f = FACE_NORMAL;

  if (neediness >= 1) {
    f.mouthCat  = 0;
    f.mouthBend = 0.6f;
    f.mouthW    = 9;
    f.blush     = 0.7f;
    f.brow      = -0.15f;
  }
  if (neediness >= 2) {
    f.mouthBend = -1.5f;
    f.brow      = -0.3f;
    f.lid       = 0.12f;
    f.blush     = 0.5f;
  }
  return f;
}

void backToNormal(unsigned long now, unsigned long ms) {
  setMood(NORMAL, now);
  morphTo(idleFace(), ms, SMOOTH);
  lookAt(0, 0);
  pokeCount = 0;
  angerLevel = 0;
  nextBlink = now + ms + 150;     // settles with a blink
  nextGlance = now + 2500;
}

// ---------------- SOUNDS FOR A PET THAT GETS IGNORED ----------------

const Note SND_ASK_4[] = {           // wailing: "waaah (hic) waaah"
  { WOBBLE, 1500, 1000, 320,  90 },
  { REST,      0,    0,  60,   0 },
  { CHIRP,  1300, 1550,  50,  70 },
  { REST,      0,    0,  50,   0 },
  { WOBBLE, 1600,  950, 420,  95 },
  END_OF_SOUND
};

const Note SND_ASK_5[] = {           // bawling: long sobs
  { WOBBLE, 1700, 1100, 260, 100 },
  { REST,      0,    0,  40,   0 },
  { WOBBLE, 1500, 1050, 120, 100 },
  { REST,      0,    0,  40,   0 },
  { WOBBLE, 1500, 1050, 120, 100 },
  { REST,      0,    0,  40,   0 },
  { WOBBLE, 1800,  900, 520, 100 },
  END_OF_SOUND
};

const Note SND_ASK_6[] = {           // an outburst: a wail, two stamps, a bigger wail
  { WOBBLE, 1800, 1200, 220, 100 },
  { GROWL,   460,  320,  80, 100 },
  { REST,      0,    0,  30,   0 },
  { GROWL,   460,  320,  80, 100 },
  { REST,      0,    0,  30,   0 },
  { WOBBLE, 1900,  900, 560, 100 },
  END_OF_SOUND
};

const Note SND_SNIFFLE[] = {         // giving up after a good cry: sniff, sniff, sigh
  { CHIRP,   900, 1100,  60, 50 },
  { REST,      0,    0,  90,  0 },
  { CHIRP,   900, 1100,  60, 50 },
  { REST,      0,    0,  90,  0 },
  { CHIRP,  1000,  600, 400, 50 },
  END_OF_SOUND
};

const Note SND_SOB[] = {             // being consoled: still sobbing, but softer
  { WOBBLE, 1500, 1100, 180, 60 },
  { REST,      0,    0,  60,  0 },
  { WOBBLE, 1400, 1000, 240, 55 },
  END_OF_SOUND
};

const Note SND_HIC[] = {             // calming: a hiccup and a small sob
  { CHIRP,  1200, 1450,  60, 60 },
  { REST,      0,    0,  70,  0 },
  { WOBBLE, 1300, 1000, 200, 50 },
  END_OF_SOUND
};

const Note SND_SNIFF[] = {           // nearly there: sniff, sniff
  { CHIRP,   900, 1100,  60, 50 },
  { REST,      0,    0,  90,  0 },
  { CHIRP,   950, 1150,  60, 45 },
  END_OF_SOUND
};

const Note SND_MM[] = {              // a small hopeful "mm?"
  { CHIRP,  1000, 1350, 150, 45 },
  END_OF_SOUND
};

// ---------------- ASKING FOR PETS ----------------

// One little plea. It is called again and again while the pet waits.
// How dramatic it gets = how far into this round it is + how many rounds it was ignored before.
void askCall(unsigned long now) {
  askIntensity = askStage + neediness;
  if (askIntensity > 5) askIntensity = 5;

  if (askIntensity == 0) {             // hopeful: big eyes, a hop
    flinch();
    morphTo(FACE_PLEASE, 450, JELLY);
    lookAt(0, -1.5f);
    startHop(now);
    playSound(SND_ASK_1);

  } else if (askIntensity == 1) {      // insistent: even bigger eyes, wiggles for attention
    Face begging = FACE_PLEASE;
    begging.eyeH  += 2;
    begging.pupil += 1;
    begging.blush  = 1.4f;

    flinch();
    morphTo(begging, 450, JELLY);
    lookAt(0, -1.5f);
    startHop(now);
    startShake(3, 450);
    playSound(SND_ASK_2);

  } else if (askIntensity == 2) {      // teary: droops, whimpers
    morphTo(FACE_TEARY, 600, SMOOTH);
    lookAt(0, 2);
    startShake(1, 500);
    playSound(SND_ASK_3);

  } else if (askIntensity == 3) {      // wailing: mouth wide open, tears dropping
    flinch();
    morphTo(FACE_WAIL, 450, JELLY);
    lookAt(0, 2);
    startShake(2, 700);
    playSound(SND_ASK_4);

  } else if (askIntensity == 4) {      // bawling: eyes shut tight, tears streaming
    flinch();
    morphTo(FACE_BAWL, 400, JELLY);
    lookAt(0, 0);
    startShake(3, 900);
    playSound(SND_ASK_5);

  } else {                             // a full outburst: bawling, stamping, tears flying
    Face outburst = FACE_BAWL;
    outburst.mouthW    = 22;
    outburst.mouthOpen = 10;
    outburst.blush     = 1.5f;

    flinch();
    morphTo(outburst, 400, JELLY);
    lookAt(0, 0);
    startHop(now);
    startShake(5, 1300);
    playSound(SND_ASK_6);
  }

  // the needier it is, the less patiently it waits between calls
  // (but never so fast that it talks over itself)
  unsigned long wait  = askCallEvery;
  unsigned long hurry = 500UL * neediness;
  if (wait > hurry + 2200) wait -= hurry;
  else if (wait > 2200)    wait = 2200;
  nextCall = now + wait;
}

void startAsking(unsigned long now) {
  setMood(WANTING, now);
  askStage = 0;
  nextBlink = now + 1500;
  askCall(now);
}

// ---------------- CRYING ITS HEART OUT ----------------

// One sob. It is called again and again while the pet cries.
void cryCall(unsigned long now) {
  cryCalls++;
  bool outburst = (cryCalls % 3 == 0);     // every third sob is a full outburst
  askIntensity = outburst ? 5 : 4;

  Face sobbing = FACE_BAWL;
  if (outburst) {
    sobbing.mouthW    = 22;
    sobbing.mouthOpen = 10;
    sobbing.blush     = 1.5f;
  }

  flinch();
  morphTo(sobbing, 400, JELLY);
  lookAt(0, 0);
  if (outburst) startHop(now);
  startShake(outburst ? 5 : 3, outburst ? 1300 : 900);
  playSound(outburst ? SND_ASK_6 : SND_ASK_5);
  nextCall = now + 2600;
}

// Ignored once too often. It will not stop by being left alone.
void startCrying(unsigned long now) {
  setMood(CRYING, now);
  criedOut = false;
  cryCalls = 0;
  cryCall(now);
}

// It has cried itself out. Asleep now, but still sad until somebody makes it up to it.
void cryItselfToSleep(unsigned long now) {
  criedOut = true;

  Face asleep = FACE_ASLEEP;
  asleep.brow      = -0.5f;
  asleep.mouthBend = -1.5f;
  asleep.blush     = 0.5f;
  morphTo(asleep, 1200, SMOOTH);
  lookAt(0, 0);
  playSound(SND_SNIFFLE);
}

// ---------------- GIVING UP ON A ROUND ----------------

void giveUpAsking(unsigned long now) {
  neediness++;                       // being ignored is remembered

  if (neediness >= patience) {       // and this was once too often
    neediness = patience;
    startCrying(now);
    return;
  }

  // not yet: it mopes for a moment, and the next round starts one step more dramatic
  askStage = 3;

  Face dejected = FACE_TEARY;
  dejected.lid = 0.4f;
  dejected.blush = 0.6f;
  morphTo(dejected, 700, SMOOTH);
  lookAt(0, 4);
  playSound(askIntensity >= 3 ? SND_SNIFFLE : SND_SIGH);
}

// ---------------- BEING PETTED ----------------

void startLoved(unsigned long now) {
  setMood(LOVED, now);
  petCount = 1;
  lookAt(0, 0);

  flinch();
  morphTo(FACE_LOVED, 450, JELLY);
  startHop(now);
  spawnHeart(10, 42);
  spawnHeart(118, 44);
  spawnHeart(64, 30);

  // the longer it was kept waiting, the bigger the relief: a second wave of hearts
  if (neediness >= 1) spawnHeart(10, 60);
  if (neediness >= 2) spawnHeart(118, 62);
  if (neediness >= 3) spawnHeart(64, 40);
  neediness = 0;                  // content again: next time it asks nicely

  playSound(SND_SQUEE);
  nextPurr  = now + soundLength(SND_SQUEE) + 120;
  nextHeart = now + 400;
}

void petAgain(unsigned long now) {
  petCount++;

  flinch();
  morphTo(FACE_LOVED, 400, JELLY);
  startHop(now);
  spawnNextHeart();
  spawnNextHeart();

  const Note *squeak = (petCount & 1) ? SND_YAY_2 : SND_YAY_1;
  playSound(squeak);
  nextPurr  = now + soundLength(squeak) + 120;
  nextHeart = now + 400;
}

// ---------------- BEING CONSOLED (pets and an apology) ----------------

// How upset it still is: 3 sobbing, 2 crying, 1 sniffling, 0 nearly ready to forgive you.
int upsetLevel() {
  float left = neediness * (1.0f - comfort / comfortNeeded);   // ignored rounds not yet made up for
  int level = (int)(left / 0.75f);
  return level > 3 ? 3 : level;
}

// Shows how it is doing right now, with a little sound. Called again while you keep petting.
void showConsoleStage(unsigned long now) {
  if (consoleStage >= 3) {             // still sobbing, but it has noticed you
    Face sobbing = FACE_BAWL;
    sobbing.mouthW    = 14;
    sobbing.mouthOpen = 6;
    morphTo(sobbing, 500, SMOOTH);
    lookAt(0, 0);
    playSound(SND_SOB);

  } else if (consoleStage == 2) {      // eyes open again, still crying
    Face crying = FACE_WAIL;
    crying.mouthOpen = 3.5f;
    crying.mouthW    = 10;
    morphTo(crying, 500, SMOOTH);
    lookAt(0, -1);
    playSound(SND_HIC);

  } else if (consoleStage == 1) {      // down to sniffles, looking up at you
    morphTo(FACE_TEARY, 500, SMOOTH);
    lookAt(0, -2);
    playSound(SND_SNIFF);

  } else {                             // a small wobbly smile
    Face hopeful = FACE_PLEASE;
    hopeful.brow      = -0.15f;
    hopeful.mouthCat  = 0;
    hopeful.mouthBend = 2;
    hopeful.blush     = 1.4f;
    morphTo(hopeful, 500, SMOOTH);
    lookAt(0, -1.5f);
    playSound(SND_MM);
  }
  nextCall = now + 1400;
}

// A touch after it has been ignored. One tap will not do: it wants making up to.
void startConsoling(unsigned long now) {
  setMood(CONSOLED, now);
  comfort = 0;
  comfortNeeded = (float)sorryTime * neediness;
  lastComfortTick = now;
  nextBlink = now + 1200;

  consoleStage = upsetLevel();
  startHop(now);                       // a little start: somebody came
  showConsoleStage(now);
}

// ---------------- TOUCHED WHEN IT DID NOT ASK ----------------

void showSurprised(int level) {  // level 1 to 3
  setMood(SURPRISED, millis());
  lookAt(0, 0);

  Face target = FACE_SURPRISED;
  target.eyeH      += 2 * (level - 1);
  target.eyeW      += 1 * (level - 1);
  target.pupil     -= 0.75f * (level - 1);
  target.mouthOpen += 0.75f * (level - 1);

  flinch();
  morphTo(target, 420, JELLY);

  startled = true;
  startledStart = millis();
  if (level >= 3) startShake(2, 300);

  if (level == 1)      playSound(SND_OH);
  else if (level == 2) playSound(SND_OH_OH);
  else                 playSound(SND_WHOA);
}

// The cross face for each anger level, 1 to maxAnger. Everything gets worse.
Face angryFace(int level) {
  Face f = FACE_ANGRY;
  int extra = level - 1;

  f.brow   += 0.11f * extra;      // brows slam down
  f.eyeH   -= 2.0f * extra;       // eyes narrow
  f.eyeW   += 0.6f * extra;
  f.eyeY   += 0.4f * extra;
  f.pupil  -= 0.6f * extra;       // pupils shrink to furious dots
  f.blush  += 0.1f * extra;       // goes red in the face
  f.mouthW += 1.6f * extra;

  if (level >= 4) {               // from here on it is shouting
    f.mouthOpen = 4 + (level - 4);
    f.mouthBend = -3;
    f.mouthY    = 48;
  } else {
    f.mouthBend -= 0.5f * extra;
  }
  return f;
}

// Poked at top anger: it starts to spin, and every further poke spins it faster.
void spinFaster(unsigned long now) {
  if (!spinning || spinStopping) {
    spinning = true;
    spinStopping = false;
    spinSpeed = 1.5f;
    spinTick = now;
  } else {
    spinSpeed += 0.8f;
    if (spinSpeed > spinTopSpeed) spinSpeed = spinTopSpeed;
  }
  dizzy = false;
}

void showAngry(int level, bool alreadyAtMax) {
  unsigned long now = millis();
  setMood(ANGRY, now);
  angerLevel = level;
  lookAt(0, 0);
  nextCool = now;

  flinch();
  morphTo(angryFace(level), 360, POP);
  startShake(1 + level, 300 + 60 * level);
  buzz(vibeBase + vibeStep * level, 300 + 60 * level);     // it buzzes with rage, harder every level

  if (alreadyAtMax) {             // still poking at the top level: it spins with rage
    spinFaster(now);
    buzz(255, 600);                                        // full-power tantrum
    tantrums++;
    playSound((tantrums & 1) ? SND_SPIN : SND_TANTRUM_2);
  }
  else if (level == 1) playSound(SND_HMPH);
  else if (level == 2) playSound(SND_GRR);
  else if (level == 3) playSound(SND_GRRAH);
  else if (level == 4) playSound(SND_RAH);
  else if (level == 5) playSound(SND_RAH_RAH);
  else {
    tantrums = 0;
    playSound(SND_TANTRUM_1);
  }
}

// Left alone at last: come down one step.
void coolDown(unsigned long now) {
  if (spinning) {
    if (!spinStopping) {
      // the spin winds down and comes to rest the right way up
      spinStopping  = true;
      spinStopStart = now;
      spinFrom = spinAngle;
      spinTo   = ceilf(spinAngle / TWO_PI + spinSpeed * 0.5f) * TWO_PI;
    }
    return;                       // the rest of the cooling waits until it has stopped
  }

  angerLevel--;

  if (angerLevel >= 1) {
    morphTo(angryFace(angerLevel), 500, SMOOTH);
    playSound(SND_HMF);
    nextCool = now + coolStepTime;
  } else {
    // nearly over it: one last pout, looking away
    setMood(SULKING, now);
    morphTo(FACE_SULK, 500, SMOOTH);
    lookAt(-6, 1);
    playSound(SND_POUT);
    nextBlink = now + 900;
  }
}

// ---------------- TOUCH ----------------

bool isTouched() {
  return touchRead(TOUCH_PIN) < touchThreshold;
}

// A touch nobody asked for: surprise first, then anger that keeps climbing.
void uninvitedTouch() {
  if (mood == SULKING) {                   // it had only just calmed down
    showAngry(2, false);
  } else if (mood == ANGRY) {              // crosser and crosser
    if (angerLevel < maxAnger) showAngry(angerLevel + 1, false);
    else                       showAngry(maxAnger, true);
  } else {
    pokeCount++;
    if (pokeCount <= 3) showSurprised(pokeCount);
    else                showAngry(1, false);
  }
}

void handleTouch(unsigned long now) {
  bool touched = isTouched();
  if (touched) lastContact = now;

  if (touched && !wasTouched &&
      now - lastTouch > debounceTime) {

    lastTouch = now;
    nextHoldPoke = now + holdStepTime;

    bool hurt = (neediness > 0);           // it has been ignored and nobody has made up for it yet

    if (mood == LOVED)                     petAgain(now);         // more pets, more joy
    else if (mood == CONSOLED)             comfort += 500;        // every fresh stroke helps a little extra
    else if (mood == CRYING ||
             (hurt && (mood == WANTING || mood == NORMAL)))
                                           startConsoling(now);   // it needs making up to first
    else if (mood == WANTING)              startLoved(now);       // it asked for this
    else                                   uninvitedTouch();
  }

  // a finger that just stays there uninvited is poke after poke after poke
  else if (touched && wasTouched &&
           (mood == SURPRISED || mood == ANGRY || mood == SULKING ||
            (mood == NORMAL && neediness == 0)) &&
           due(now, nextHoldPoke)) {

    nextHoldPoke = now + holdStepTime;
    uninvitedTouch();
  }

  wasTouched = touched;
}

// ---------------- PICKED UP AND TILTED ----------------

// Wide eyes, tiny pupils, worried brows: "um, what is happening?"
Face uneasyFace() {
  Face f = FACE_NORMAL;
  f.eyeH     += 3;
  f.eyeW     += 1;
  f.pupil    -= 3;
  f.brow      = -0.3f;
  f.mouthCat  = 0;
  f.mouthBend = -1;
  f.mouthW    = 8;
  f.mouthOpen = 1.5f;
  f.blush     = 0.6f;
  return f;
}

// First it only gets uneasy. A slow glide into the face, no jolt.
void showUneasy(unsigned long now) {
  setMood(SURPRISED, now);            // put down again, it will sigh with relief and calm down
  lookAt(0, 0);
  morphTo(uneasyFace(), 600, SMOOTH);
  playSound(SND_OH);
}

// Then annoyed, and a little more each time. Slow and smooth: no flinch, no pop.
void showTiltAnnoyed(unsigned long now, int level) {
  setMood(ANGRY, now);
  angerLevel = level;
  nextCool = now;                     // it starts cooling down once it has been put down
  lookAt(0, 0);
  morphTo(angryFace(level), 900, SMOOTH);
  buzz(90 + 20 * level, 350 + 100 * level);          // a gentler buzz than a poke gets
  if (level == 1)      playSound(SND_HMPH);
  else if (level == 2) playSound(SND_GRR);
  else                 playSound(SND_GRRAH);
}

// ---------------- MOTION (MPU6500) ----------------

void handleMotion(unsigned long now, bool shook) {
  if (!mpuOk) return;

  // shaken: the same as an uninvited poke
  if (shook && (mood == NORMAL || mood == SURPRISED || mood == ANGRY || mood == SULKING)) {
    lastContact = now;                     // so it does not start calming down mid-shake
    nextHoldPoke = now + holdStepTime;
    uninvitedTouch();
  }

  // picked up and held tilted: uneasy at first, then annoyed, then a bit crosser, until it is put down
  bool reacts = (mood == NORMAL || mood == SURPRISED || mood == ANGRY || mood == SULKING);
  if (heldTilted && reacts) {
    lastContact = now;                 // being held counts as contact, so it does not cool down yet

    if (tiltStage == 0) {
      tiltStage = 1;
      nextTiltStep = now + tiltAnnoyAfter;
      if (mood != ANGRY) showUneasy(now);
    } else if (due(now, nextTiltStep)) {
      int next = (mood == ANGRY) ? angerLevel + 1 : 1;
      if (next <= tiltAngerCap) showTiltAnnoyed(now, next);
      nextTiltStep = now + tiltEscalateEvery;
      tiltStage++;
    }
  }
  if (!heldTilted) tiltStage = 0;

  // rocked: the same as being petted
  if (rocking) {
    bool hurt = (neediness > 0);
    if (mood == CRYING || (hurt && (mood == WANTING || mood == NORMAL)))
      startConsoling(now);
    else if (mood == WANTING)
      startLoved(now);

    if (mood == LOVED || mood == CONSOLED) lastContact = now;
  }
}

// ---------------- WHAT HAPPENS AS TIME PASSES ----------------

void updateMood(unsigned long now) {
  bool leftAlone = !wasTouched && now - lastContact > resetDelay;
  bool petted    = wasTouched || rocking;      // a finger on the pad, or being rocked

  if (mood == NORMAL) {
    // time to ask for pets (but not the instant it has settled down)
    if (due(now, nextAsk) && now - moodStart > 3000) {
      startAsking(now);
    }
  }

  else if (mood == WANTING) {
    unsigned long asked = now - moodStart;

    if (askStage == 3) {
      // gave up on this round: mope for a moment, then wait for the next one
      if (asked > askTime + 2500) {
        backToNormal(now, 600);
        nextAsk = nextAskTime(now);
      }
    } else if (asked >= askTime) {
      giveUpAsking(now);                        // ignored again (this may be once too often)
    } else {
      int stage = (int)(asked * 3 / askTime);   // each round has three parts, each more desperate
      if (stage != askStage) {
        askStage = stage;
        askCall(now);
      } else if (due(now, nextCall)) {
        askCall(now);
      }
    }
  }

  else if (mood == CRYING) {
    // nothing here ends the crying for good. Only being consoled does.
    if (!criedOut) {
      if (now - moodStart > cryTime) cryItselfToSleep(now);
      else if (due(now, nextCall))   cryCall(now);
    }
  }

  else if (mood == CONSOLED) {
    unsigned long passed = now - lastComfortTick;
    lastComfortTick = now;

    if (petted)                        comfort += passed;           // every moment of petting counts
    else if (now - lastContact > 1500) comfort -= passed * 0.5f;    // stop too soon and it slips back
    if (comfort < 0) comfort = 0;

    if (comfort >= comfortNeeded) {
      startLoved(now);                           // forgiven!
    } else if (!petted && now - lastContact > 4000) {
      // you walked away before it felt better
      if (neediness >= patience) {
        startCrying(now);
      } else {
        playSound(SND_SNIFFLE);
        backToNormal(now, 700);
      }
    } else {
      int level = upsetLevel();
      if (level != consoleStage) {
        consoleStage = level;
        showConsoleStage(now);
      } else if (petted && due(now, nextCall)) {
        showConsoleStage(now);
      }
    }
  }

  else if (mood == LOVED) {
    if (petted) {
      // a finger is resting on it: hearts keep coming and it purrs
      if (due(now, nextHeart)) {
        spawnNextHeart();
        nextHeart = now + 380;
      }
      if (due(now, nextPurr)) {
        playSound(SND_PURR);
        nextPurr = now + soundLength(SND_PURR);
      }
    } else if (now - lastContact > lovedTime) {
      // the pets have stopped: one content little hum, then back to idling
      playSound(SND_CONTENT);
      backToNormal(now, 700);
      nextAsk = nextAskTime(now);
    }
  }

  else if (mood == SURPRISED) {
    if (leftAlone) {
      playSound(SND_PHEW);
      backToNormal(now, 450);
    }
  }

  else if (mood == ANGRY) {
    if (spinning) {
      if (spinStopping) {
        float k = (float)(now - spinStopStart) / 1500.0f;
        if (k >= 1) {
          // it has stopped, the right way up, and it is very dizzy
          spinning = false;
          spinStopping = false;
          spinAngle = 0;
          spinSpeed = 0;
          dizzy = true;
          dizzyUntil = now + 2400;
          morphTo(FACE_DIZZY, 300, POP);
          playSound(SND_DIZZY);
        } else {
          float u = 1 - k;                       // fast at first, then slower and slower
          spinAngle = spinFrom + (spinTo - spinFrom) * (1 - u * u * u);
        }
      } else {
        spinAngle += spinSpeed * TWO_PI * (now - spinTick) / 1000.0f;
        spinAngle = fmodf(spinAngle, TWO_PI);
      }
      spinTick = now;
    }

    if (dizzy) {
      // the room is still going round: its eyes roll
      lookAt(5 * cosf(now / 90.0f), 3 * sinf(now / 90.0f));

      if (due(now, dizzyUntil)) {
        dizzy = false;
        lookAt(0, 0);
        angerLevel = maxAnger - 1;               // all that spinning took some of the rage out
        morphTo(angryFace(angerLevel), 500, SMOOTH);
        playSound(SND_HMF);
        nextCool = now + coolStepTime;
      }
    } else if (leftAlone && due(now, nextCool)) {
      coolDown(now);                             // it only cools down once the poking has stopped
    }
  }

  else if (mood == SULKING) {
    if (now - moodStart > sulkTime) {
      backToNormal(now, 500);
    }
  }
}

// ---------------- IDLE LIFE ----------------

// Places the eyes like to wander to: { sideways, up or down }
const int8_t glances[][2] = {
  { -6, 0 }, { 6, 0 }, { -5, -2 }, { 5, -2 }, { 0, -3 }, { -5, 2 }, { 5, 2 }
};
const int glanceCount = sizeof(glances) / sizeof(glances[0]);

void updateIdle(unsigned long now) {
  bool mayBlink = (mood == NORMAL || mood == WANTING || mood == SULKING || mood == CONSOLED);

  if (mayBlink && !blinking && due(now, nextBlink)) {
    blinking = true;
    blinkStart = now;
    // now and then it blinks twice in a row, but never three times
    bool blinkAgain = !blinkedTwice && random(100) < 25;
    blinkedTwice = blinkAgain;
    nextBlink = now + (blinkAgain ? 320 : random(2000, 5000));
  }

  if (mood != NORMAL) { tiltLooking = false; return; }    // its eyes only wander when it is idling

  // tilted: the eyes slide downhill and stay there until it is level again
  float tx, ty;
  if (mpuOk && tiltEyes(tx, ty)) {
    lookAt(tx, ty);
    tiltLooking = true;
    nextGlance = now + 1500;
    return;
  }
  if (tiltLooking) {
    tiltLooking = false;
    lookAt(0, 0);
  }

  if (due(now, nextGlance)) {
    bool lookingAway = (lookToX != 0 || lookToY != 0);
    if (lookingAway) {
      lookAt(0, 0);
      nextGlance = now + random(2500, 7000);
    } else {
      int pick = random(glanceCount);
      lookAt(glances[pick][0], glances[pick][1]);
      nextGlance = now + random(500, 1400);
    }
  }
}

// ====================== SERIAL DEBUG COMMANDS ======================
// Open the Serial Monitor at 115200 baud with line ending set to "Newline" and type "help".

const char *moodName(Mood m) {
  switch (m) {
    case NORMAL:    return "NORMAL";
    case WANTING:   return "WANTING";
    case LOVED:     return "LOVED";
    case SURPRISED: return "SURPRISED";
    case ANGRY:     return "ANGRY";
    case SULKING:   return "SULKING";
    case CRYING:    return "CRYING";
    case CONSOLED:  return "CONSOLED";
  }
  return "?";
}

bool i2cAnswers(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

// Lists every device that answers on the I2C wires.
int i2cScan() {
  int found = 0;
  for (uint8_t addr = 1; addr < 127; addr++) {
    if (!i2cAnswers(addr)) continue;
    found++;
    Serial.printf("    0x%02X", addr);
    if (addr == 0x3C || addr == 0x3D)      Serial.print("  <- looks like the OLED");
    else if (addr == 0x68 || addr == 0x69) Serial.print("  <- looks like the MPU6500 gyro");
    Serial.println();
  }
  if (found == 0) Serial.println("    (nothing answered: check SDA/SCL wires, power and ground)");
  return found;
}

int readWhoAmI() {            // -1 if the sensor does not answer
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x75);
  if (Wire.endTransmission(false) != 0) return -1;
  if (Wire.requestFrom((uint8_t)MPU_ADDR, (size_t)1) != 1) return -1;
  return Wire.read();
}

// ---- value-... : print the current numbers ----

void valueGyro() {
  Serial.println("[value-gyro]");
  if (!mpuOk) {
    Serial.println("  MPU6500 not available (it was not found at start-up). Try test-gyro.");
    return;
  }
  float ax, ay, az, gx, gy, gz;
  if (!mpuRead(ax, ay, az, gx, gy, gz)) {
    Serial.println("  read failed: the sensor stopped answering");
    return;
  }
  unsigned long now = millis();
  float tx = 0, ty = 0;
  bool tilted = tiltEyes(tx, ty);

  Serial.printf("  accel  x %+.3f  y %+.3f  z %+.3f g   (total %.3f g, about 1.0 when still)\n",
                ax, ay, az, sqrtf(ax * ax + ay * ay + az * az));
  Serial.printf("  gyro   x %+.1f  y %+.1f  z %+.1f deg/s   (smoothed speed %.1f)\n", gx, gy, gz, gyroMag);
  Serial.printf("  rest pose  x %+.3f  y %+.3f  z %+.3f g\n", accelRest[0], accelRest[1], accelRest[2]);
  Serial.printf("  tilt from rest: %s", tilted ? "tilted" : "level");
  if (tilted) Serial.printf("  (eyes would look %.1f, %.1f)", tx, ty);
  Serial.println();
  Serial.printf("  held tilted: %s  (lean %.2f g, hand fidget %.1f, face leaning %.0f deg, stage %d)\n",
                heldTilted ? "YES" : "no", tiltAmount, handNoise, faceTilt * 57.296f, tiltStage);
  Serial.printf("  rocking: %s   last shake: ", rocking ? "YES" : "no");
  if (lastShake == 0) Serial.println("never");
  else                Serial.printf("%lu ms ago\n", now - lastShake);
  Serial.printf("  motion input: %s\n", due(now, quietUntil) ? "active" : "paused (motor just ran)");
}

void valueMotor() {
  unsigned long now = millis();
  Serial.println("[value-motor]");
  Serial.printf("  pin %d, PWM %d Hz, weakest working duty %d\n", VIBE_PIN, vibeFreq, vibeMin);
  Serial.printf("  duty now: %d / 255  (%s)\n", vibeDuty, vibeDuty > 0 ? "VIBRATING" : "off");
  if (!due(now, vibeUntil)) Serial.printf("  buzz in progress: strength %d, %ld ms left\n", vibeStrength, (long)(vibeUntil - now));
  else                      Serial.println("  no buzz in progress");
  Serial.printf("  angry-spin rumble: %s (spin speed %.2f turns/s)\n", spinning ? "ON" : "off", spinSpeed);
}

void valueTouch() {
  int raw = touchRead(TOUCH_PIN);
  Serial.println("[value-touch]");
  Serial.printf("  pin %d, raw reading %d, threshold %d\n", TOUCH_PIN, raw, touchThreshold);
  Serial.printf("  the sketch counts a reading BELOW the threshold as touched -> %s\n",
                raw < touchThreshold ? "TOUCHED" : "not touched");
}

// ---- test-... : exercise one part and say whether it looks healthy ----

void testGyro() {
  Serial.println("[test-gyro]");
  Serial.printf("  I2C address 0x%02X: ", MPU_ADDR);
  if (!i2cAnswers(MPU_ADDR)) {
    Serial.println("NO ANSWER");
    Serial.println("  Devices that did answer:");
    i2cScan();
    Serial.println("  Check VCC (3V3), GND, SDA (21), SCL (22) and the AD0 pin (low = 0x68, high = 0x69).");
    return;
  }
  Serial.println("answers");
  int who = readWhoAmI();
  Serial.printf("  WHO_AM_I = 0x%02X  ", who);
  if (who == 0x70)      Serial.println("(genuine MPU6500)");
  else if (who == 0x68) Serial.println("(MPU6050 or a clone: should still work)");
  else if (who == 0x71 || who == 0x73) Serial.println("(MPU9250 / MPU9255: should still work)");
  else                  Serial.println("(unexpected chip, it may or may not work)");

  if (!mpuOk) {
    Serial.println("  starting the sensor (keep it still)...");
    setupMotion();
  }
  if (!mpuOk) { Serial.println("  FAIL: could not read samples"); return; }

  Serial.println("  sampling for 3 seconds: keep it still for the first half, then tilt and shake it");
  float magMin = 99, magMax = 0, magSum = 0, gyroPeak = 0;
  int n = 0, bad = 0;
  unsigned long start = millis(), lastLine = 0;
  while (millis() - start < 3000) {
    float ax, ay, az, gx, gy, gz;
    if (!mpuRead(ax, ay, az, gx, gy, gz)) { bad++; delay(5); continue; }
    float mag = sqrtf(ax * ax + ay * ay + az * az);
    float turn = sqrtf(gx * gx + gy * gy + gz * gz);
    magMin = min(magMin, mag);
    magMax = max(magMax, mag);
    magSum += mag;
    gyroPeak = max(gyroPeak, turn);
    n++;
    if (millis() - lastLine > 300) {
      lastLine = millis();
      Serial.printf("    a %+.2f %+.2f %+.2f g   g %+7.1f %+7.1f %+7.1f deg/s\n", ax, ay, az, gx, gy, gz);
    }
    delay(5);
  }
  if (n == 0) { Serial.println("  FAIL: every read failed"); return; }

  float mean = magSum / n;
  Serial.printf("  %d samples, %d failed reads\n", n, bad);
  Serial.printf("  total acceleration: mean %.2f g, min %.2f, max %.2f\n", mean, magMin, magMax);
  Serial.printf("  fastest turn seen: %.0f deg/s\n", gyroPeak);
  if (mean < 0.7f || mean > 1.4f)
    Serial.println("  WARNING: still-pose gravity should read about 1.0 g. Odd value: loose wires or a damaged chip?");
  else
    Serial.println("  accelerometer looks healthy (gravity is about 1 g)");
  if (gyroPeak < 3)
    Serial.println("  gyro saw no movement: fine if you held it still, otherwise move it and run the test again");
  else
    Serial.println("  gyro responds to movement");
}

void testScreen() {
  Serial.println("[test-screen]");
  Serial.printf("  I2C address 0x3C: %s\n", i2cAnswers(0x3C) ? "answers" : "NO ANSWER (try 0x3D, run dbg to scan the bus)");
  Serial.println("  watch the screen: all white, then border and text, then stripes");

  display.clearDisplay();
  display.fillRect(0, 0, 128, 64, SH110X_WHITE);
  display.display();
  delay(800);

  display.clearDisplay();
  display.drawRect(0, 0, 128, 64, SH110X_WHITE);
  display.drawLine(0, 0, 127, 63, SH110X_WHITE);
  display.drawLine(127, 0, 0, 63, SH110X_WHITE);
  display.fillRect(20, 20, 88, 24, SH110X_BLACK);
  display.setTextColor(SH110X_WHITE);
  display.setTextSize(2);
  display.setCursor(24, 25);
  display.print("SCREEN OK");
  display.display();
  delay(1500);

  display.clearDisplay();
  for (int x = 0; x < 128; x += 8) display.fillRect(x, 0, 4, 64, SH110X_WHITE);
  display.display();
  delay(800);

  Serial.println("  done. Missing pixels, a shifted picture or a blank screen mean a wiring or driver problem.");
}

void testMotor() {
  Serial.printf("[test-motor] pin %d\n", VIBE_PIN);
  Serial.println("  the motor will run at three strengths; hold it or feel it with a finger");
  const int levels[] = { 120, 180, 255 };
  float bestSwing = 0;

  for (int i = 0; i < 3; i++) {
    Serial.printf("  duty %d / 255 for 800 ms ... ", levels[i]);
    ledcWrite(VIBE_PIN, levels[i]);
    float lo = 99, hi = 0;
    unsigned long t = millis();
    while (millis() - t < 800) {
      float ax, ay, az, gx, gy, gz;
      if (mpuOk && mpuRead(ax, ay, az, gx, gy, gz)) {
        float mag = sqrtf(ax * ax + ay * ay + az * az);
        lo = min(lo, mag);
        hi = max(hi, mag);
      }
      delay(4);
    }
    ledcWrite(VIBE_PIN, 0);
    if (mpuOk) {
      float swing = hi - lo;
      bestSwing = max(bestSwing, swing);
      Serial.printf("the sensor felt %.2f g of shaking\n", swing);
    } else {
      Serial.println("done (no gyro to confirm it, so go by feel)");
    }
    delay(500);
  }

  if (mpuOk) {
    if (bestSwing < 0.05f)
      Serial.println("  The sensor felt almost nothing. If you felt nothing either: check the transistor, resistor, diode direction and motor power.");
    else
      Serial.println("  Motor vibration detected: the output works.");
  }
  quietUntil = millis() + 600;
}

void testTouch() {
  Serial.println("[test-touch] 6 seconds: leave the pad alone, then touch it and hold");
  int lo = 1000000, hi = -1000000;
  unsigned long start = millis(), lastLine = 0;
  while (millis() - start < 6000) {
    int raw = touchRead(TOUCH_PIN);
    lo = min(lo, raw);
    hi = max(hi, raw);
    if (millis() - lastLine > 250) {
      lastLine = millis();
      Serial.printf("    raw %d  %s\n", raw, raw < touchThreshold ? "TOUCHED" : "-");
    }
    delay(10);
  }
  Serial.printf("  lowest %d, highest %d, current threshold %d\n", lo, hi, touchThreshold);
  if (hi - lo < 10) {
    Serial.println("  The reading never changed. Touch the pad during the test, and check the wire on pin 13.");
  } else {
    Serial.printf("  A threshold between the two readings would separate touch from no touch, for example %d.\n", (lo + hi) / 2);
    Serial.println("  The sketch treats readings BELOW the threshold as touched. Try it live with: set-touch <number>");
  }
}

void testSound() {
  Serial.println("[test-sound] playing the start-up chirp (MAX98357A: BCLK 26, LRC 25, DIN 27)");
  playSound(SND_HELLO);
}

// ---- dbg : everything we know ----

void dbgAll() {
  unsigned long now = millis();
  Serial.println("\n================ DBG ================");

  Serial.println("[board]");
  Serial.printf("  chip %s rev %d, %d core(s), %lu MHz\n", ESP.getChipModel(), ESP.getChipRevision(),
                ESP.getChipCores(), (unsigned long)ESP.getCpuFreqMHz());
  Serial.printf("  flash %lu KB, free heap %lu bytes (lowest %lu)\n",
                (unsigned long)(ESP.getFlashChipSize() / 1024), (unsigned long)ESP.getFreeHeap(),
                (unsigned long)ESP.getMinFreeHeap());
  Serial.printf("  SDK %s, uptime %lu s\n", ESP.getSdkVersion(), now / 1000);

  Serial.println("[i2c bus]");
  Serial.printf("  SDA %d, SCL %d, clock %lu Hz\n", OLED_SDA, OLED_SCL, (unsigned long)Wire.getClock());
  Serial.println("  devices found:");
  i2cScan();

  Serial.println("[screen]");
  Serial.printf("  SH1106 128x64 at 0x3C: %s\n", i2cAnswers(0x3C) ? "answers" : "NO ANSWER");
  Serial.printf("  frames drawn so far: %lu\n", frameCount);

  Serial.println("[gyro]");
  Serial.printf("  MPU6500 at 0x%02X: %s\n", MPU_ADDR, i2cAnswers(MPU_ADDR) ? "answers" : "NO ANSWER");
  int who = readWhoAmI();
  if (who >= 0) Serial.printf("  WHO_AM_I 0x%02X (0x70 = MPU6500)\n", who);
  Serial.printf("  started OK: %s, ranges +-4 g and +-500 deg/s\n", mpuOk ? "yes" : "no");
  valueGyro();

  Serial.println("[touch]");
  valueTouch();

  Serial.println("[vibration motor]");
  valueMotor();

  Serial.println("[speaker amp MAX98357A]");
  Serial.printf("  BCLK %d, LRC %d, DIN %d, %d Hz mono 16-bit, master volume %d / 32767\n",
                I2S_BCLK, I2S_LRC, I2S_DIN, sampleRate, masterVolume);

  Serial.println("[pet state]");
  Serial.printf("  mood %s for %lu ms\n", moodName(mood), now - moodStart);
  Serial.printf("  neediness %d / %d, anger level %d / %d, pokes %d, tantrums %d\n",
                neediness, patience, angerLevel, maxAnger, pokeCount, tantrums);
  Serial.printf("  spinning %s, dizzy %s, comfort %.0f / %.0f ms\n",
                spinning ? "yes" : "no", dizzy ? "yes" : "no", comfort, comfortNeeded);
  Serial.printf("  next ask for pets in %ld s\n", (long)(nextAsk - now) / 1000);
  Serial.println("=====================================");
}

void printHelp() {
  Serial.println("\n--- debug commands (type one and press Enter) ---");
  Serial.println("  help          this list");
  Serial.println("  dbg           everything about every connected part");
  Serial.println("  test-gyro     check the MPU6500 and sample it for 3 s");
  Serial.println("  test-screen   draw test patterns on the OLED");
  Serial.println("  test-motor    run the vibration motor at 3 strengths");
  Serial.println("  test-touch    watch the touch pad for 6 s and suggest a threshold");
  Serial.println("  test-sound    play a chirp through the speaker");
  Serial.println("  value-gyro    current gyro and accelerometer readings");
  Serial.println("  value-motor   current vibration motor state");
  Serial.println("  value-touch   current touch reading");
  Serial.println("  value         all three of the above");
  Serial.println("  set-touch N   change the touch threshold until reboot");
  Serial.println("  cal-gyro      learn the resting pose again (keep it still)");
  Serial.println("Tests pause the face for a few seconds.");
}

String serialLine = "";

void runCommand(String line) {
  line.trim();
  String arg = "";
  int space = line.indexOf(' ');
  if (space > 0) {
    arg = line.substring(space + 1);
    arg.trim();
    line = line.substring(0, space);
  }
  line.toLowerCase();
  line.replace('_', '-');

  if      (line == "help" || line == "?")  printHelp();
  else if (line == "dbg")                  dbgAll();
  else if (line == "test-gyro")            testGyro();
  else if (line == "test-screen")          testScreen();
  else if (line == "test-motor")           testMotor();
  else if (line == "test-touch")           testTouch();
  else if (line == "test-sound")           testSound();
  else if (line == "value-gyro")           valueGyro();
  else if (line == "value-motor")          valueMotor();
  else if (line == "value-touch")          valueTouch();
  else if (line == "value")                { valueGyro(); valueMotor(); valueTouch(); }
  else if (line == "set-touch") {
    if (arg.length() == 0) {
      Serial.printf("threshold is %d. Use: set-touch <number>\n", touchThreshold);
    } else {
      touchThreshold = arg.toInt();
      Serial.printf("touch threshold is now %d (until reboot)\n", touchThreshold);
    }
  }
  else if (line == "cal-gyro") {
    Serial.println("learning the resting pose, keep it still...");
    setupMotion();
    Serial.printf("%s\n", mpuOk ? "done" : "failed: no sensor");
  }
  else {
    Serial.printf("unknown command '%s'. Type help.\n", line.c_str());
  }
}

// Reads typed characters without ever waiting, and runs a command when Enter is pressed.
void handleSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (serialLine.length() > 0) {
        String cmd = serialLine;
        serialLine = "";
        runCommand(cmd);
      }
    } else if (serialLine.length() < 40) {
      serialLine += c;
    }
  }
}

// ---------------- SETUP ----------------

void setup() {
  Serial.begin(115200);

  Wire.begin(OLED_SDA, OLED_SCL);
  display.begin(0x3C, true);

  randomSeed(analogRead(34));

  setupSound();
  setupVibe();
  setupMotion();      // keep the pet still and in its normal pose for this first moment

  // wake up: start with sleepy closed eyes and open them
  face = FACE_ASLEEP;
  morphTo(FACE_NORMAL, 900, SMOOTH);
  playSound(SND_HELLO);

  unsigned long now = millis();
  moodStart  = now;
  nextBlink  = now + 1500;
  nextGlance = now + 3500;
  nextAsk    = nextAskTime(now);

  Serial.println("\nCute Face is awake. Type 'help' for debug commands.");
}

// ---------------- MAIN LOOP ----------------

void loop() {
  unsigned long now = millis();

  handleSerial();      // any debug command typed in the Serial Monitor?
  bool shook = updateMotion(now);
  updateTilt(now);   // read the gyro: shaken, rocked or tilted?
  handleTouch(now);    // did a finger just land?
  handleMotion(now, shook);   // ...or was it shaken or rocked?
  updateMood(now);     // asking, cooling off, settling down
  updateIdle(now);     // blinks and glances
  updateVibe(now);     // drive the vibration motor
  updateFace(now);     // slide the face numbers along
  drawFace(now);       // paint one frame (this takes about 30 ms)
}
