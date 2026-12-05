#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>

// Stroke icons drawn for the companion layout. They share one 24-unit grid,
// a 2-unit stroke and round joins, and are tinted at render time.
enum class UiSymbol {
    Computer, Wifi, GamePad, Controller, Desktop, Game, ChevronRight, ChevronDown,
    Power, Plus, Refresh, Copy, Keyboard, Home, GamePads, Settings, Check, Alert
};

QIcon UiIcon(UiSymbol symbol, const QColor& color);
QPixmap UiPixmap(UiSymbol symbol, const QColor& color, int size, qreal devicePixelRatio = 1.0);

// Filled Wii U pairing symbols (0 spade, 1 heart, 2 diamond, 3 club).
QPixmap PairSymbolPixmap(int symbol, const QColor& color, int size, qreal devicePixelRatio = 1.0);
