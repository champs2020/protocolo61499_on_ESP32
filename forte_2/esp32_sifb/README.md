# ESP32 SIFB Type Library

These `.fbt` files are function-block type definitions for use in 4diac IDE 2.0.
They let developers add the ESP32 blocks to 4diac applications.

## Add the library to a 4diac project

Copy or move the `esp32_sifb` folder into the 4diac project's `Type Library`
directory. Refresh or reopen the Type Library in 4diac IDE so the blocks appear.
The library contains these definitions:

- `ESP32_IO`
- `ESP32_LOGGER`
- `ESP32_OPCUA_SERVER_1`

The `.fbt` files describe the blocks in the IDE; they do not contain the FORTE
runtime implementation. The FORTE runtime used to execute an application must
include implementations for the blocks used by that application.
