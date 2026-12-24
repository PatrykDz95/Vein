#pragma once
#include "Arduino.h"
class Preferences {
  public:
    bool begin(const char* name, bool readOnly = false);
    void end();
    size_t putString(const char* key, const char* value);
    String getString(const char* key, String defaultValue = String());
};
