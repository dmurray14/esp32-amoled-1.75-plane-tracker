#include "touch.h"
#include "pin_config.h"
#include <Arduino.h>
#include <Wire.h>
#include "TouchDrvCSTXXX.hpp"

static TouchDrvCST92xx touch;
static bool ok = false;

bool touch_init(void) {
    Wire.begin(IIC_SDA, IIC_SCL);

    pinMode(TOUCH_RST, OUTPUT);
    digitalWrite(TOUCH_RST, LOW);  delay(30);
    digitalWrite(TOUCH_RST, HIGH); delay(50);

    touch.setPins(TOUCH_RST, TOUCH_INT);
    ok = touch.begin(Wire, TOUCH_ADDR, IIC_SDA, IIC_SCL);
    if (!ok) { Serial.println("CST9217 not found"); return false; }
    touch.setMaxCoordinates(LCD_H_RES, LCD_V_RES);
    touch.setMirrorXY(true, true);
    Serial.println("CST9217 ready");
    return true;
}

uint8_t touch_read_raw(int16_t x[2], int16_t y[2]) {
    if (!ok) return 0;
    int16_t xs[2] = {0, 0}, ys[2] = {0, 0};
    uint8_t n = touch.getPoint(xs, ys, 2);
    if (n > 2) n = 2;
    for (uint8_t i = 0; i < n; i++) { x[i] = xs[i]; y[i] = ys[i]; }
    return n;
}
