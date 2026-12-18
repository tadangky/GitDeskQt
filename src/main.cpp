#include "Hosting.h"
#include "MainWindow.h"

#include <QApplication>
#include <QSettings>
#include <QStyleFactory>

static void setupIdentityAndSettings(bool migrate)
{
    QCoreApplication::setApplicationName(QStringLiteral("GitDesk Qt"));
    QCoreApplication::setOrganizationName(QStringLiteral("GitDeskQt"));
    QCoreApplication::setApplicationVersion(QStringLiteral(GITDESK_VERSION));
    // Settings live in a plain INI file (Windows: %APPDATA%\GitDeskQt, Linux: ~/.config/GitDeskQt).
    // GITDESK_CONFIG_DIR points it elsewhere, e.g. for tests that must not touch the real settings.
    QSettings::setDefaultFormat(QSettings::IniFormat);
    const QString configDir = qEnvironmentVariable("GITDESK_CONFIG_DIR");
    if (!configDir.isEmpty()) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, configDir);
        return;
    }
#ifdef Q_OS_WIN
    if (migrate) {
        // One-time move from the registry, where versions before 0.2 stored their settings.
        QSettings ini;
        QSettings reg(QSettings::NativeFormat, QSettings::UserScope, QCoreApplication::organizationName(),
                      QCoreApplication::applicationName());
        if (ini.allKeys().isEmpty() && !reg.allKeys().isEmpty()) {
            const QStringList keys = reg.allKeys();
            for (const QString &k : keys)
                ini.setValue(k, reg.value(k));
        }
    }
#else
    Q_UNUSED(migrate)
#endif
}

int main(int argc, char *argv[])
{
    // git runs this executable as GIT_ASKPASS to get the token of a connected account.
    if (Hosting::isAskPassInvocation()) {
        QCoreApplication app(argc, argv);
        setupIdentityAndSettings(false);
        return Hosting::runAskPass(argc, argv);
    }

    QApplication app(argc, argv);
    setupIdentityAndSettings(true);
    QApplication::setDesktopFileName(QStringLiteral("gitdesk-qt")); // Wayland/X11 window grouping
    // Fusion looks the same on Windows, Linux and macOS; colors come from Theme.
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

#ifdef Q_OS_WIN
    QFont f(QStringLiteral("Segoe UI"));
    f.setPointSizeF(9.5);
    QApplication::setFont(f);
#endif

    MainWindow w;
    w.show();
    return app.exec();
}
