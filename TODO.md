# AQM Fan Controller - Rev 2 TODO

## Schematic / Layout Changes

- [x] Add reverse polarity diode (SS34, SMA footprint) in series with +12V input on J1. Protects Mini360 and C1 (electrolytic) from reverse bias damage.
- [x] Fix ESP32-C3 SuperMini footprint: antenna cutout is drawn at pin 5 end but should be at pin 21 end (same bug as aqm_sensor board). Move the PCB keepout zone to match.
- [x] Add I2C pull-up resistors: 2x 4.7K (1206) from SDA and SCL to +3.3V

## Silkscreen / Documentation

- [x] Add test points for +12V, +5V, +3.3V, GND
- [x] Add polarity labels (+/-) on J1 (12V In) and J2 (Fan) silkscreen

## Schematic Cleanup

- [x] Standardize capacitor value notation: C3="100nF", C4="0.1uf", C5="0.1uF" are all the same value with inconsistent notation. Pick one format.
- [x] Fix +3.3V net class assignment: currently assigned to "GND" net class, should be its own class or in "+5V" class
