// M5StickS3 Universal IR Remote — PlatformIO / Arduino
//
// Learn up to three IR remotes, one button at a time, on-device, and replay
// them from a two-button screen UI. No voice assistant. No cloud.
//
// Build: PlatformIO, board `m5stack-sticks3`, framework Arduino.
//   pio run -e m5stack-sticks3 -t upload

#include <M5Unified.h>
#include <Preferences.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <IRutils.h>

// ---- Hardware (M5StickS3 / K150) -------------------------------------------
const uint16_t kRecvPin = 42;   // IR demodulated input
const uint16_t kSendPin = 46;   // IR LED output
const uint16_t kCarrier = 38;   // kHz

// ---- Button template (shared by every remote) ------------------------------
const int MAX_BUTTONS = 24;
const int MAX_REMOTES = 3;

const char* BUTTON_NAMES[MAX_BUTTONS] = {
    "Power", "Vol+", "Vol-", "Chan+", "Chan-", "Mute", "Input", "OK",
    "Up", "Down", "Left", "Right", "Menu", "Back", "Home", "Play",
    "Pause", "Stop", "REW", "FF", "0", "1", "2", "3",
};

struct ButtonCode {
    bool learned = false;
    uint16_t type = decode_type_t::UNKNOWN;   // decode_type_t as int
    uint64_t value = 0;
    uint16_t bits = 0;
    String raw = "";                          // comma-separated uS timings
};

struct Remote {
    String name;
    bool complete = false;
    ButtonCode code[MAX_BUTTONS];
};

Remote remotes[MAX_REMOTES];

// ---- IR --------------------------------------------------------------------
IRrecv irrecv(kRecvPin, 1024, 15, true);
IRsend irsend(kSendPin);
decode_results results;

// ---- UI --------------------------------------------------------------------
enum class Screen { HOME, TRAIN, USE };

Screen screen = Screen::HOME;
int selIndex = 0;        // index into the current menu list
int curRemote = 0;       // remote slot being trained / used
int curButton = 0;       // button index being trained / highlighted

uint32_t toastUntil = 0;
String toastText;

Preferences prefs;

// ---- Small helpers ---------------------------------------------------------
void toast(const char* msg, uint32_t ms = 700) {
    toastText = msg;
    toastUntil = millis() + ms;
}

void drawToast() {
    if (millis() >= toastUntil) return;
    M5.Lcd.fillRect(10, 100, 115, 40, TFT_DARKGREEN);
    M5.Lcd.setTextColor(TFT_WHITE);
    M5.Lcd.setTextSize(2);
    M5.Lcd.setCursor(20, 112);
    M5.Lcd.print(toastText);
}

// ---- Persistence -----------------------------------------------------------
void loadAll() {
    for (int r = 0; r < MAX_REMOTES; r++) {
        String nk = "r" + String(r) + ".name";
        remotes[r].name = prefs.getString(nk.c_str(), "");
        remotes[r].complete = prefs.getBool(("r" + String(r) + ".done").c_str(), false);
        for (int b = 0; b < MAX_BUTTONS; b++) {
            String base = "r" + String(r) + ".b" + String(b);
            if (!prefs.getBool((base + ".learned").c_str(), false)) continue;
            remotes[r].code[b].learned = true;
            remotes[r].code[b].type = prefs.getUShort((base + ".type").c_str(), 0);
            remotes[r].code[b].value = prefs.getULong64((base + ".value").c_str(), 0);
            remotes[r].code[b].bits = prefs.getUShort((base + ".bits").c_str(), 0);
            remotes[r].code[b].raw = prefs.getString((base + ".raw").c_str(), "");
        }
    }
}

void saveButton(int r, int b) {
    String base = "r" + String(r) + ".b" + String(b);
    ButtonCode& c = remotes[r].code[b];
    prefs.putBool((base + ".learned").c_str(), c.learned);
    prefs.putUShort((base + ".type").c_str(), c.type);
    prefs.putULong64((base + ".value").c_str(), c.value);
    prefs.putUShort((base + ".bits").c_str(), c.bits);
    prefs.putString((base + ".raw").c_str(), c.raw);
}

void saveRemoteMeta(int r) {
    prefs.putString(("r" + String(r) + ".name").c_str(), remotes[r].name);
    prefs.putBool(("r" + String(r) + ".done").c_str(), remotes[r].complete);
}

// ---- Screen drawing --------------------------------------------------------
void drawHeader(const char* title) {
    M5.Lcd.fillScreen(TFT_BLACK);
    M5.Lcd.setTextColor(TFT_YELLOW);
    M5.Lcd.setTextSize(2);
    M5.Lcd.setCursor(4, 4);
    M5.Lcd.print(title);
    M5.Lcd.drawFastHLine(0, 24, 135, TFT_DARKGREEN);
}

void drawHome() {
    drawHeader("IR REMOTE");
    const char* items[MAX_REMOTES + 1];
    items[0] = "Train";
    for (int r = 0; r < MAX_REMOTES; r++) {
        static String buf;
        buf = "R" + String(r + 1) + ": " + (remotes[r].name.length() ? remotes[r].name : "--");
        if (remotes[r].complete) buf += "  OK";
        items[r + 1] = buf.c_str();
    }
    M5.Lcd.setTextSize(2);
    for (int i = 0; i <= MAX_REMOTES; i++) {
        M5.Lcd.setCursor(8, 34 + i * 22);
        M5.Lcd.setTextColor(i == selIndex ? TFT_GREEN : TFT_WHITE);
        M5.Lcd.print(i == selIndex ? ">" : " ");
        M5.Lcd.print(items[i]);
    }
    drawToast();
}

void drawTrain() {
    drawHeader("TRAIN");
    M5.Lcd.setTextSize(2);
    M5.Lcd.setTextColor(TFT_WHITE);
    M5.Lcd.setCursor(8, 34);
    M5.Lcd.print("R"); M5.Lcd.print(curRemote + 1); M5.Lcd.print(": ");
    M5.Lcd.print(remotes[curRemote].name.length() ? remotes[curRemote].name : "--");
    M5.Lcd.setCursor(8, 56);
    M5.Lcd.print("Btn: "); M5.Lcd.print(BUTTON_NAMES[curButton]);
    M5.Lcd.setTextSize(1);
    M5.Lcd.setCursor(8, 84);
    M5.Lcd.print("Point remote at puck,");
    M5.Lcd.setCursor(8, 94);
    M5.Lcd.print("press the button.");
    M5.Lcd.setTextSize(2);
    if (remotes[curRemote].code[curButton].learned) {
        M5.Lcd.setTextColor(TFT_GREEN);
        M5.Lcd.setCursor(8, 120);
        M5.Lcd.print("captured OK");
    } else {
        M5.Lcd.setTextColor(TFT_CYAN);
        M5.Lcd.setCursor(8, 120);
        M5.Lcd.print("waiting...");
    }
    drawToast();
}

void drawUse() {
    drawHeader("SEND");
    M5.Lcd.setTextSize(2);
    int start = curButton - (curButton % 6);
    for (int i = 0; i < 6; i++) {
        int b = start + i;
        if (b >= MAX_BUTTONS) break;
        M5.Lcd.setCursor(8, 30 + i * 20);
        M5.Lcd.setTextColor(b == curButton ? TFT_GREEN : TFT_WHITE);
        M5.Lcd.print(b == curButton ? ">" : " ");
        M5.Lcd.print(BUTTON_NAMES[b]);
        if (!remotes[curRemote].code[b].learned) M5.Lcd.print(" -");
    }
    drawToast();
}

void redraw() {
    switch (screen) {
        case Screen::HOME:  drawHome();  break;
        case Screen::TRAIN: drawTrain(); break;
        case Screen::USE:   drawUse();   break;
    }
}

// ---- IR capture + send -----------------------------------------------------
void captureCurrent() {
    ButtonCode& c = remotes[curRemote].code[curButton];
    c.learned = true;
    c.type = static_cast<uint16_t>(results.decode_type);
    c.value = results.value;
    c.bits = results.bits;
    c.raw = "";
    for (uint16_t i = 1; i < results.rawlen; i++) {
        if (i > 1) c.raw += ",";
        c.raw += String(results.rawbuf[i] * kRawTick);
    }
    saveButton(curRemote, curButton);
    // A remote is "usable" once Power (index 0) is learned.
    if (curButton == 0 && !remotes[curRemote].complete) {
        remotes[curRemote].complete = true;
        saveRemoteMeta(curRemote);
    }
    toast("SAVED");
}

void sendCurrent() {
    ButtonCode& c = remotes[curRemote].code[curButton];
    if (!c.learned) { toast("NOT LEARNED"); return; }
    if (c.type == decode_type_t::UNKNOWN && c.raw.length()) {
        // Rebuild a raw buffer from stored timings.
        uint16_t raw[256];
        int n = 0;
        char buf[c.raw.length() + 1];
        c.raw.toCharArray(buf, c.raw.length() + 1);
        char* p = strtok(buf, ",");
        while (p && n < 256) { raw[n++] = (uint16_t)atoi(p) / kRawTick; p = strtok(nullptr, ","); }
        irsend.sendRaw(raw, n, kCarrier);
    } else {
        irsend.send(static_cast<decode_type_t>(c.type), c.value, c.bits);
    }
    toast("SENT");
}

// ---- setup -----------------------------------------------------------------
void setup() {
    M5.begin();
    M5.Lcd.setRotation(1);
    M5.Lcd.setTextColor(TFT_WHITE);
    M5.Lcd.setTextSize(2);

    prefs.begin("irremote", false);
    loadAll();
    if (remotes[0].name.length() == 0) {  // first boot: default names
        remotes[0].name = "TV";
        remotes[1].name = "Device 2";
        remotes[2].name = "Device 3";
        saveRemoteMeta(0); saveRemoteMeta(1); saveRemoteMeta(2);
    }

    irsend.begin();
    irrecv.setTolerance(30);
    irrecv.enableIRIn();

    M5.Lcd.fillScreen(TFT_BLACK);
    M5.Lcd.setCursor(4, 60);
    M5.Lcd.print("IR REMOTE");
    M5.Lcd.setTextSize(1);
    M5.Lcd.setCursor(4, 100);
    M5.Lcd.print("A up  B down");
    M5.Lcd.setCursor(4, 112);
    M5.Lcd.print("hold B select/send");
    delay(900);
    redraw();
}

// ---- loop ------------------------------------------------------------------
void loop() {
    M5.update();

    // IR capture (only in TRAIN).
    if (screen == Screen::TRAIN && irrecv.decode(&results)) {
        captureCurrent();
        irrecv.resume();
    }

    bool shortA = M5.BtnA.wasPressed();
    bool shortB = M5.BtnB.wasPressed();
    bool longA = M5.BtnA.pressedFor(800);
    bool longB = M5.BtnB.pressedFor(800);

    switch (screen) {
        case Screen::HOME:
            if (shortA) { selIndex = (selIndex - 1 + MAX_REMOTES + 1) % (MAX_REMOTES + 1); redraw(); }
            if (shortB) { selIndex = (selIndex + 1) % (MAX_REMOTES + 1); redraw(); }
            if (longB) {
                if (selIndex == 0) {
                    screen = Screen::TRAIN; curRemote = 0; curButton = 0; redraw();
                } else {
                    curRemote = selIndex - 1;
                    screen = remotes[curRemote].complete ? Screen::USE : Screen::TRAIN;
                    curButton = 0; redraw();
                }
            }
            break;

        case Screen::TRAIN:
            if (shortA) { curButton = (curButton - 1 + MAX_BUTTONS) % MAX_BUTTONS; redraw(); }
            if (shortB) { curButton = (curButton + 1) % MAX_BUTTONS; redraw(); }
            if (longB) { /* re-capture */ toast("RE-CAPTURE"); redraw(); }
            if (longA) { screen = Screen::HOME; selIndex = 0; redraw(); }
            break;

        case Screen::USE:
            if (shortA) { curButton = (curButton - 1 + MAX_BUTTONS) % MAX_BUTTONS; redraw(); }
            if (shortB) { curButton = (curButton + 1) % MAX_BUTTONS; redraw(); }
            if (longB) { sendCurrent(); redraw(); }
            if (longA) { screen = Screen::HOME; selIndex = 0; redraw(); }
            break;
    }

    // Refresh toast area once expired.
    if (toastUntil && millis() >= toastUntil) { toastUntil = 0; redraw(); }
}
