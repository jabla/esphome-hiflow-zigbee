# lcd_power

Power saving for a small SPI panel next to a sleepy chip (ESP32-C6, ESP32-H2), used by the
Waveshare ESP32-C6-LCD-1.47 board. Works with the light sleep of ESPHome's `power_management`.
Without light sleep it is a plain PWM output.

```yaml
output:
  - platform: lcd_power
    id: lcd_backlight
    pin: GPIO22
    frequency: 20kHz   # 1 kHz to 100 kHz, 20 kHz by default
```

- The backlight output keeps its PWM running while the chip light-sleeps. ESPHome's `ledc`
  output clocks the LEDC from the PLL, which stops in light sleep, so a lit panel used to keep
  the chip awake all day. This output clocks it from the internal RC_FAST oscillator
  (17.5 MHz on the C6: 9 bits of duty at 20 kHz; 8.5 MHz on the H2: 8 bits) and has ESP-IDF
  keep that clock and the pin running in light sleep. At level 0 it lets go of the clock
  again, so at night RC_FAST sleeps too. Should RC_FAST not reach the frequency, the output
  falls back to the PLL and keeps the chip awake while lit, with a warning in the log.
- `lcd_power::set_panel_sleep(id(display), true|false)`, from a lambda: sends SLPIN or SLPOUT
  to a panel driven by ESPHome's `mipi_spi` (ST7789 and other MIPI DCS controllers). In sleep
  the controller draws a few uA instead of a few mA; its frame memory stays and can still be
  written. The ST7789 wants 120 ms between the two commands: a change that comes sooner goes
  out from a timer once they have passed, so the main loop does not wait. The 5 ms it wants
  after each command happen in the call.

Things to know:

- All LEDC timers of the C6 and H2 share one clock source, so this output does not go
  together with ESPHome's `ledc` output. It uses LEDC timer 0 and channel 0.
- RC_FAST is an RC oscillator (about +-7 %), fine for a backlight, not for anything that
  needs an exact frequency.
