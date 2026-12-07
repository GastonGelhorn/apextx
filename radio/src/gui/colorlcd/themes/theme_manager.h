/*
 * Copyright (C) EdgeTX
 *
 * Based on code named
 *   opentx - https://github.com/opentx/opentx
 *   th9x - http://code.google.com/p/th9x
 *   er9x - http://code.google.com/p/er9x
 *   gruvin9x - http://code.google.com/p/gruvin9x
 *
 * License GPLv2: http://www.gnu.org/licenses/gpl-2.0.html
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */
#pragma once
#include <stdlib.h>

#include <algorithm>

#include "colors.h"
#include "static.h"
#include "debug.h"
#include "edgetx.h"
#include "sdcard.h"
#include "nb4_palettes.h"

struct ColorEntry
{
    LcdColorIndex colorNumber;
    uint32_t colorValue;

    bool operator== (const ColorEntry &a) { return this->colorNumber == a.colorNumber; }
};

class ThemeFile
{
 public:
    ThemeFile() {}
    ThemeFile(std::string themePath, bool loadYAML = true);

    virtual ~ThemeFile() {}

    ThemeFile& operator= (const ThemeFile& theme);

    void serialize();
    bool isValid() const { return valid; }
    bool isBuiltin() const { return builtin; }

    std::string getPath() { return path; }
    std::string getName() { return name; }
    std::string getAuthor() { return author; }
    std::string getInfo() { return info; }

    ColorEntry *getColorEntryByIndex(LcdColorIndex colorNumber) {
        int n = 0;
        for (auto colorEntry : colorList) {
            if (colorEntry.colorNumber == colorNumber)
                return &colorList[n];
            n++;
        }

        return nullptr;
    }
    
    void setName(const std::string& name) { this->name = name; }
    void setAuthor(const std::string& author) { this->author = author; }
    void setInfo(const std::string& info) { this->info = info; }
    void setPath(const std::string& path) { this->path = path; }

    std::vector<ColorEntry>& getColorList() { return colorList; }
    void setColor(LcdColorIndex colorIndex, uint32_t color);

    virtual std::vector<std::string> getThemeImageFileNames();
    void applyTheme();

    static constexpr int AUTHOR_LENGTH = 50;
    static constexpr int INFO_LENGTH = 255;

  protected:
    bool valid = true;
    bool builtin = false;
    std::string path;
    std::string name;
    std::string author;
    std::string info;
    std::vector<ColorEntry> colorList;
    std::vector<std::string> _imageFileNames;
#if defined(RADIO_NB4_FAMILY)
    // Read from the optional "nb4:" section; not written back by serialize().
    Nb4ThemeExt nb4Ext;
#endif

    void applyColors();
    void applyBackground();

    void deSerialize();
};

class ThemePersistance
{
  public:
    ThemePersistance()
    {
    }

    static ThemePersistance *instance() {
      return &themePersistance;
    }

    void loadDefaultTheme();
    void setDefaultTheme(int index);
    static char **getColorNames();
    bool deleteThemeByIndex(int index);
    bool createNewTheme(const std::string& name, ThemeFile &theme);

    std::vector<std::string> getNames()
    {
        std::vector<std::string> names;
        for (auto theme:themes) {
            names.emplace_back(theme->getName());
        }

        return names;
    }

    void applyTheme(int index)
    {
      if (index >= 0 && index < (int)themes.size()) {
        auto theme = themes[index];
        theme->applyTheme();
      }
    }

    inline int getThemeIndex() {return currentTheme;}
    inline void setThemeIndex(int index) { currentTheme = index;}
    inline bool isDefaultTheme() { auto t = getCurrentTheme(); return t && t->isBuiltin(); }

    inline ThemeFile* getCurrentTheme() 
    { 
      if (currentTheme >= 0 && currentTheme < (int)themes.size())
        return themes[currentTheme];
      return nullptr;
    }

    inline ThemeFile* getThemeByIndex(int index) 
    { 
      if (index >= 0 && index < (int) themes.size())
        return themes[index]; 
      return nullptr;
    }

    void refresh();

  protected:
    std::vector<ThemeFile *> themes;
    int currentTheme = 0;
    void scanForThemes();
    void insertDefaultTheme();
    void clearThemes();
    void scanThemeFolder(char *fullPath);

    static ThemePersistance themePersistance;
};

class HeaderDateTime : public Window
{
 public:
  HeaderDateTime(Window* parent, int x, int y);

  void setColor(LcdFlags color);

  static LAYOUT_VAL_SCALED(HDR_DATE_WIDTH, 45)
  static LAYOUT_VAL_SCALED(HDR_DATE_HEIGHT, 12)
  static LAYOUT_VAL_SCALED(HDR_DATE_LINE2, 15)

 protected:
  lv_obj_t *date = nullptr;
  lv_obj_t *time = nullptr;
  struct gtm lastTime = { 0 };

  void checkEvents() override;
};

class HeaderIcon : public
#if defined(RADIO_NB4_FAMILY)
    Window
#else
    StaticIcon
#endif
{
 public:
  HeaderIcon(Window *parent, EdgeTxIcon icon, std::function<void()> action = nullptr);
  HeaderIcon(Window *parent, const char* iconFile, std::function<void()> action = nullptr);

  void setIcon(EdgeTxIcon newIcon);

 protected:
  std::function<void()> action;
  StaticIcon* icon = nullptr;

  void onClicked() override
  {
    if (action) action();
  }
};

class HeaderBackIcon : public StaticIcon
{
 public:
  HeaderBackIcon(Window *parent, std::function<void()> action = nullptr);

 protected:
  std::function<void()> action;

  void onClicked() override
  {
    if (action) action();
  }
};

#if defined(RADIO_NB4_FAMILY)
// Applies the current theme again, so its background matches a new display
// orientation.
void nb4ReloadThemeBackground();
#endif

class UsbSDConnected : public Window
{
 public:
  UsbSDConnected();
};
