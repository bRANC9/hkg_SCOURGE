/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors */
/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * Quick Test setup for tools/qmlrender (AmbientPage).
 *
 * The ambient package ships no Qt harness of its own, so the render tool brings
 * this one: the vendor singletons the page reads (ConstantModel, AppHomeModel,
 * HomeThemeHelper, QML_Handler, HMIEVENTS) as plain mock objects.  No OEM code
 * runs; the page's own file and the shared components are what is exercised.
 */
#include <QtQuickTest/quicktest.h>
#include <QQmlEngine>
#include <QQmlContext>
#include <qqml.h>

class Model : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool isWideScr MEMBER wide NOTIFY isWideScrChanged)
    Q_PROPERTY(bool isAtOtherApp MEMBER other NOTIFY isAtOtherAppChanged)
    Q_PROPERTY(bool sysPopupShowing MEMBER popup NOTIFY sysPopupShowingChanged)
    Q_PROPERTY(bool requestHomeByPP MEMBER home NOTIFY requestHomeByPPChanged)
    Q_PROPERTY(int currentScreen MEMBER screen NOTIFY currentScreenChanged)
    Q_PROPERTY(int currentHomeAdvancedPageIdx MEMBER page NOTIFY currentHomeAdvancedPageIdxChanged)
public:
    bool wide = true, other = false, popup = false, home = false;
    int screen = 0, page = 0;
signals:
    void isWideScrChanged(); void isAtOtherAppChanged(); void sysPopupShowingChanged();
    void requestHomeByPPChanged(); void currentScreenChanged(); void currentHomeAdvancedPageIdxChanged();
    void buttonBackClicked();
};

class Constants : public QObject {
    Q_OBJECT
    Q_PROPERTY(int SCREEN_WIDTH MEMBER width CONSTANT)
    Q_PROPERTY(int MENU_BAR_Y MEMBER top CONSTANT)
    Q_PROPERTY(QString GENERAL_COLOR_BUTTON_GREY MEMBER buttonGrey CONSTANT)
    Q_PROPERTY(QString GENERAL_COLOR_FOCUS_GREY MEMBER focusGrey CONSTANT)
    Q_PROPERTY(QString GENERAL_COLOR_PROGRESS_BLUE MEMBER progressBlue CONSTANT)
    Q_PROPERTY(QString GENERAL_COLOR_WHITE MEMBER white CONSTANT)
    Q_PROPERTY(int FONT_SIZE_15 MEMBER f15 CONSTANT)
    Q_PROPERTY(int FONT_SIZE_12 MEMBER f12 CONSTANT)
    Q_PROPERTY(int FONT_SIZE_40 MEMBER f40 CONSTANT)
    Q_PROPERTY(int FONT_SIZE_16 MEMBER f16 CONSTANT)
    Q_PROPERTY(int FONT_SIZE_17 MEMBER f17 CONSTANT)
    Q_PROPERTY(int FONT_SIZE_18 MEMBER f18 CONSTANT)
    Q_PROPERTY(int FONT_SIZE_21 MEMBER f21 CONSTANT)
    Q_PROPERTY(int FONT_SIZE_24 MEMBER f24 CONSTANT)
    Q_PROPERTY(int FONT_SIZE_39 MEMBER f39 CONSTANT)
public:
    int width = 1280, top = 90;
    QString buttonGrey = "#222222", focusGrey = "#555555";
    QString progressBlue = "#2196F3", white = "#FFFFFF";
    int f12 = 12, f15 = 15, f16 = 16, f17 = 17, f18 = 18, f21 = 21, f24 = 24, f39 = 39, f40 = 40;
};

class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString normalTextColor MEMBER normal CONSTANT)
    Q_PROPERTY(QString disableTextColor MEMBER disabled CONSTANT)
public:
    QString normal = "#FFFFFF", disabled = "#777777";
};

class Handler : public QObject {
    Q_OBJECT
public slots:
    void qmlSendEvtKey(int) {}
};

class HmiEvents : public QObject {
    Q_OBJECT
public:
    enum Event { EVT_HOME_SOUND_BEEP_PLAY = 1, EVT_HOME_SOUND_TICK_PLAY = 2 };
    Q_ENUM(Event)
};

class AppHomeEnum : public QObject {
    Q_OBJECT
};

class Setup : public QObject {
    Q_OBJECT
    Model model;
    Constants constants;
    Theme theme;
    Handler handler;
    HmiEvents hmi;
    AppHomeEnum appHomeEnum;
public slots:
    void qmlEngineAvailable(QQmlEngine *engine) {
        static bool registered = false;
        if (!registered) {
            qmlRegisterSingletonInstance("HMIEVENTS", 1, 0, "HMIEVENTS", &hmi);
            qmlRegisterSingletonInstance("AppHome_Enum", 1, 0, "AppHome_Enum", &appHomeEnum);
            registered = true;
        }
        engine->rootContext()->setContextProperty("AppHomeModel", &model);
        engine->rootContext()->setContextProperty("ConstantModel", &constants);
        engine->rootContext()->setContextProperty("HomeThemeHelper", &theme);
        engine->rootContext()->setContextProperty("QML_Handler", &handler);
        engine->rootContext()->setContextProperty("DEVICE_WIDTH", 1920);
        engine->rootContext()->setContextProperty("DEVICE_HEIGHT", 720);
    }
};
QUICK_TEST_MAIN_WITH_SETUP(ambient_render, Setup)
#include "setup.moc"
