/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors */
/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * Minimal vendor singleton mock for rendering CanPage.qml offscreen
 * (tools/qmlrender).  Only what the CAN monitor actually touches: the page
 * headers, the layout constants and the theme helper.  No OEM code, no car.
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
    void requestHomeByPPChanged(); void currentScreenChanged();
    void currentHomeAdvancedPageIdxChanged();
    void buttonBackClicked();
};

class Constants : public QObject {
    Q_OBJECT
    Q_PROPERTY(int SCREEN_WIDTH MEMBER width CONSTANT)
    Q_PROPERTY(int MENU_BAR_Y MEMBER top CONSTANT)
    Q_PROPERTY(QString GENERAL_COLOR_BUTTON_GREY MEMBER buttonGrey CONSTANT)
    Q_PROPERTY(QString GENERAL_COLOR_FOCUS_GREY MEMBER focusGrey CONSTANT)
    Q_PROPERTY(int FONT_SIZE_15 MEMBER f15 CONSTANT)
    Q_PROPERTY(int FONT_SIZE_18 MEMBER f18 CONSTANT)
    Q_PROPERTY(int FONT_SIZE_21 MEMBER f21 CONSTANT)
    Q_PROPERTY(int FONT_SIZE_24 MEMBER f24 CONSTANT)
    Q_PROPERTY(int FONT_SIZE_39 MEMBER f39 CONSTANT)
public:
    int width = 1280, top = 90;
    QString buttonGrey = "#222222", focusGrey = "#555555";
    int f15 = 15, f18 = 18, f21 = 21, f24 = 24, f39 = 39;
};

class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString normalTextColor MEMBER text CONSTANT)
public:
    QString text = "#FFFFFF";
};

class Define : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString home_bg_icon_n MEMBER iconN CONSTANT)
    Q_PROPERTY(QString home_bg_icon_p MEMBER iconP CONSTANT)
public:
    QString iconN = "", iconP = "";
};

class Handler : public QObject {
    Q_OBJECT
public slots:
    void qmlSendEvtKey(int) {}
};

class HmiEvents : public QObject {
    Q_OBJECT
public:
    enum Event { EVT_HOME_SOUND_BEEP_PLAY = 1 };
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
    Define define;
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
        engine->rootContext()->setContextProperty("defineModel", &define);
        engine->rootContext()->setContextProperty("QML_Handler", &handler);
        engine->rootContext()->setContextProperty("DEVICE_WIDTH", 1920);
        engine->rootContext()->setContextProperty("DEVICE_HEIGHT", 720);
    }
};
QUICK_TEST_MAIN_WITH_SETUP(cand_page, Setup)
#include "setup.moc"
