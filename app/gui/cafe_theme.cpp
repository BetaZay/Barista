#include "cafe_theme.h"
#include <QApplication>
#include <QFile>
#include <QFontDatabase>
#include <QPalette>
#include <QWidget>

// Companion theme. One cool paper ground, white cards, ink text and a single
// blue that marks the primary action, selection and the live connection path.
// Tokens: ground #edefea, well #e2e6e0, card #ffffff, ink #17212b,
// secondary #3d4842, muted #525e57, line #cbd2ca, accent #0a6fb3.
void RegisterCafeFont()
{
    static bool registered = false;
    if (registered) return;
    registered = true;
    for (const char* weight : {"Regular", "Medium", "SemiBold", "Bold"})
        QFontDatabase::addApplicationFont(QString(":/barista/fonts/Figtree-%1.ttf").arg(weight));
}

void ApplyCafeTheme(QWidget* widget)
{
    RegisterCafeFont();
    if (QFontDatabase::families().contains("Figtree")) {
        QFont font("Figtree");
        font.setPixelSize(13);
        widget->setFont(font);
    }
    QPalette colors = widget->palette();
    colors.setColor(QPalette::Window,QColor("#edefea"));
    colors.setColor(QPalette::WindowText,QColor("#17212b"));
    colors.setColor(QPalette::Base,QColor("#ffffff"));
    colors.setColor(QPalette::AlternateBase,QColor("#f4f6f3"));
    colors.setColor(QPalette::Text,QColor("#17212b"));
    colors.setColor(QPalette::Button,QColor("#ffffff"));
    colors.setColor(QPalette::ButtonText,QColor("#17212b"));
    colors.setColor(QPalette::Highlight,QColor("#0a6fb3"));
    colors.setColor(QPalette::HighlightedText,QColor("#ffffff"));
    colors.setColor(QPalette::Mid,QColor("#cbd2ca"));
    colors.setColor(QPalette::PlaceholderText,QColor("#6b766f"));
    colors.setColor(QPalette::Disabled,QPalette::Text,QColor("#7b867f"));
    colors.setColor(QPalette::Disabled,QPalette::ButtonText,QColor("#7b867f"));
    colors.setColor(QPalette::Disabled,QPalette::WindowText,QColor("#7b867f"));
    widget->setPalette(colors);
    widget->setStyleSheet(R"(
        QWidget { color: #17212b; font-size: 13px; }
        QMainWindow, QDialog, QWidget#appRoot, QWidget[page="true"] { background: #edefea; }
        QLabel { background: transparent; }
        QLabel:disabled { color: #7b867f; }

        QLabel#appTitle { font-size: 16px; font-weight: 700; }
        QLabel#sessionStatus { font-size: 12px; font-weight: 600; border-radius: 11px; padding: 4px 10px;
            background: #ffffff; color: #3d4842; }
        QLabel#sessionStatus[tone="good"] { background: #dceefa; color: #08548a; }
        QLabel#sessionStatus[tone="warning"] { background: #ffe9c2; color: #6b4500; }
        QLabel#sessionStatus[tone="bad"] { background: #fbe3e0; color: #8c2a23; }
        QLabel[heading="true"] { font-size: 18px; font-weight: 700; }
        QLabel[subheading="true"] { font-size: 13px; font-weight: 600; color: #3d4842; }
        QLabel[hint="true"] { font-size: 12px; color: #525e57; }
        QLabel[nodeTitle="true"] { font-size: 15px; font-weight: 600; }
        QLabel[nodeTitle="true"]:disabled { color: #17212b; }
        QLabel[nodeDetail="true"] { font-size: 13px; color: #525e57; }
        QLabel[nodeDetail="true"][active="true"] { color: #0a6fb3; }
        QLabel[modeTitle="true"] { font-size: 14px; font-weight: 600; }
        QLabel[modeDetail="true"] { font-size: 12px; color: #525e57; }
        QLabel#applicationName { font-size: 15px; font-weight: 600; }
        QLabel#applicationSummary, QLabel#sessionSummary { font-size: 12px; color: #525e57; }

        QFrame[card="true"] { background: #ffffff; border: 0; border-radius: 20px; }
        QFrame#message, QFrame[notice="info"] { background: #dceefa; border-radius: 14px; }
        QFrame#message QLabel, QFrame[notice="info"] QLabel { color: #08305a; }
        QFrame[notice="warn"] { background: #fff4e0; border: 1px solid #f0cf94; border-radius: 12px; }
        QFrame[notice="warn"] QLabel { color: #5a3a00; }
        QFrame[notice="warn"] QPushButton { background: transparent; border: 1px solid #d9b87a; color: #5a3a00; padding: 7px 12px; }
        QFrame[notice="warn"] QPushButton:hover { background: #ffe9c2; }
        QFrame[notice="warn"] QPushButton[fix="true"] { background: #17212b; border: 0; color: #ffffff; font-weight: 600; }
        QFrame[notice="warn"] QPushButton[fix="true"]:hover { background: #2c3a47; }
        QFrame[notice="warn"] QPushButton:disabled { color: #9c8a6a; border-color: #ecdcbc; background: transparent; }
        QFrame#pathLine { background: #d9ded7; border: 0; border-radius: 1px; }
        QFrame#pathLine[lit="true"] { background: #0a6fb3; }
        QLabel[pathDot="true"] { border: 2px solid #d0d6ce; border-radius: 20px; background: #ffffff; }
        QLabel[pathDot="true"][state="lit"] { border-color: #0a6fb3; background: #0a6fb3; }
        QLabel[pathDot="true"][state="active"] { border-color: #0a6fb3; background: #ffffff; }
        QLabel[pathDot="true"][state="error"] { border-color: #e0a848; background: #fff4e0; }

        QPushButton { background: #ffffff; border: 1px solid #cbd2ca; border-radius: 10px; padding: 9px 14px; color: #17212b; }
        QPushButton:hover { background: #f4f6f3; }
        QPushButton:pressed { background: #e9ece7; }
        QPushButton:focus { border-color: #0a6fb3; }
        QPushButton:disabled { color: #7b867f; background: #f1f3ef; border-color: #dde1db; }
        QPushButton[primary="true"] { background: #0a6fb3; border: 0; border-radius: 16px; color: #ffffff;
            font-size: 15px; font-weight: 700; padding: 15px 18px; }
        QPushButton[primary="true"]:hover { background: #08548a; }
        QPushButton[primary="true"]:focus { border: 2px solid #8ccbf0; }
        QPushButton[primary="true"]:disabled { background: #d9ded7; color: #5f6a63; }
        QPushButton[primary="true"][quiet="true"] { background: #ffffff; border: 1px solid #cbd2ca; color: #17212b; }
        QPushButton[primary="true"][quiet="true"]:hover { background: #f4f6f3; }
        QPushButton[primary="true"][quiet="true"]:disabled { background: #f1f3ef; color: #7b867f; }
        QPushButton[nav="true"] { background: transparent; border: 0; border-radius: 12px; padding: 10px; font-weight: 600; color: #3d4842; }
        QPushButton[nav="true"]:hover { background: #e2e6e0; }
        QPushButton[nav="true"]:checked { background: #17212b; color: #ffffff; }
        QPushButton[nav="true"]:focus { border: 2px solid #8ccbf0; }
        QPushButton[iconOnly="true"] { padding: 0; border-radius: 10px; min-width: 36px; max-width: 36px; min-height: 36px; max-height: 36px; }
        QPushButton[node="true"] { background: transparent; border: 0; border-radius: 12px; padding: 0; text-align: left; }
        QPushButton[node="true"]:hover { background: #f4f6f3; }
        QPushButton[node="true"]:disabled { background: transparent; }
        QPushButton[modeOption="true"] { background: transparent; border: 0; border-radius: 14px; padding: 0; text-align: left; }
        QPushButton[modeOption="true"]:hover { background: #e4e8e2; }
        QPushButton[modeOption="true"]:checked { background: #ffffff; }
        QPushButton[modeOption="true"]:focus { border: 2px solid #8ccbf0; }
        QPushButton[modeOption="true"]:disabled { background: transparent; }
        QPushButton[modeOption="true"]:checked:disabled { background: #ffffff; }
        QLabel[modeTile="true"] { background: #e2e6e0; border-radius: 10px; }
        QLabel[modeTile="true"][selected="true"] { background: #0a6fb3; }
        QPushButton[choice="true"] { text-align: left; padding: 9px 11px; border: 1.5px solid #d5dad3; }
        QPushButton[choice="true"]:checked { border-color: #0a6fb3; background: #ffffff; }
        QPushButton[link="true"] { background: transparent; border: 0; padding: 4px; color: #0a6fb3; font-weight: 600; }
        QPushButton[link="true"]:hover { color: #08548a; }
        QLabel[pairSymbol="true"] { background: #17212b; border-radius: 14px; }

        QComboBox, QLineEdit, QListWidget, QPlainTextEdit { background: #ffffff; color: #17212b; border: 1px solid #cbd2ca;
            border-radius: 10px; padding: 8px 10px; selection-background-color: #0a6fb3; selection-color: #ffffff; }
        QComboBox:focus, QLineEdit:focus, QPlainTextEdit:focus { border-color: #0a6fb3; }
        QComboBox:disabled, QLineEdit:disabled { color: #7b867f; background: #f4f6f3; }
        QLineEdit[readOnly="true"] { background: #f4f6f3; }
        QComboBox { padding-right: 34px; }
        QComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: top right; width: 30px; border: 0; background: transparent; }
        QComboBox::down-arrow { image: url(:/barista/icons/dropdown.svg); width: 14px; height: 14px; }
        QComboBox QAbstractItemView { background: #ffffff; color: #17212b; border: 1px solid #cbd2ca;
            selection-background-color: #dceefa; selection-color: #08305a; outline: 0; padding: 4px; }
        QCheckBox { spacing: 10px; }
        QCheckBox::indicator { width: 18px; height: 18px; border: 1.5px solid #9aa59e; border-radius: 5px; background: #ffffff; }
        QCheckBox::indicator:checked { background: #0a6fb3; border-color: #0a6fb3; image: url(:/barista/icons/check.svg); }
        QCheckBox::indicator:focus { border-color: #0a6fb3; }
        QCheckBox::indicator:disabled { background: #f1f3ef; border-color: #dde1db; }

        QListWidget#savedGamePads { background: transparent; border: 0; padding: 0; outline: 0; }
        QListWidget#savedGamePads::item { background: #ffffff; border: 2px solid transparent; border-radius: 16px; padding: 10px 12px; color: #17212b; }
        QListWidget#savedGamePads::item:hover { background: #f4f6f3; }
        QListWidget#savedGamePads::item:selected { background: #ffffff; border-color: #0a6fb3; color: #17212b; }

        QScrollArea { border: 0; background: transparent; }
        QScrollArea > QWidget > QWidget { background: transparent; }
        QTabWidget::pane { border: 0; background: transparent; }
        QTabWidget#settingsTabs QTabBar { background: #e2e6e0; border-radius: 12px; }
        QTabWidget#settingsTabs QTabBar::tab { background: transparent; color: #3d4842; border: 0; border-radius: 9px;
            padding: 8px 6px; margin: 4px 2px; font-weight: 600; }
        QTabWidget#settingsTabs QTabBar::tab:selected { background: #ffffff; color: #17212b; }
        QTabWidget#settingsTabs QTabBar::tab:hover:!selected { background: #d6dbd4; }
        QScrollBar:vertical { background: transparent; width: 8px; margin: 2px; }
        QScrollBar::handle:vertical { background: #c3cbc2; min-height: 28px; border-radius: 3px; }
        QScrollBar::handle:vertical:hover { background: #a9b3a9; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }
        QGroupBox { background: #ffffff; border: 0; border-radius: 20px; margin-top: 22px; padding: 18px 14px 12px; font-weight: 600; }
        QGroupBox::title { subcontrol-origin: margin; left: 6px; top: 0; padding: 0 4px; color: #3d4842; }
        QProgressBar { background: #e2e6e0; border: 0; border-radius: 3px; max-height: 6px; min-height: 6px; }
        QProgressBar::chunk { background: #0a6fb3; border-radius: 3px; }
        QMenuBar, QMenu { background: #ffffff; color: #17212b; }
        QMenu { border: 1px solid #cbd2ca; padding: 4px; }
        QMenu::item { padding: 6px 14px; border-radius: 6px; }
        QMenu::item:selected { background: #dceefa; color: #08305a; }
        QToolTip { background: #17212b; color: #ffffff; border: 0; padding: 6px 8px; }
    )");
}
