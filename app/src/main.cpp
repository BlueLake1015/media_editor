#include "Icons.h"
#include "MainWindow.h"
#include "Theme.h"

#include <XvMedia/XvCatalog.h>

#include <QApplication>
#include <QCommandLineParser>
#include <QEventLoop>
#include <QPainter>
#include <QPixmap>
#include <QSplashScreen>

#include <thread>

int main(int argc, char **argv)
{
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("XvMediaEditor"));
    app.setApplicationVersion(QStringLiteral(XV_VERSION));
    app.setDesktopFileName(QStringLiteral("xvmediaeditor"));
    app.setWindowIcon(appIcon());
    Theme::apply(app);

    QCommandLineParser parser;
    parser.setApplicationDescription(QApplication::translate("main", "Edits, converts and merges video and audio files."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("files"), QApplication::translate("main", "Files, folders or addresses."), QStringLiteral("[files...]"));
    parser.process(app);

    // Trying the encoders of the graphics card can take a second or two
    QPixmap picture(420, 120);
    picture.fill(Theme::panel);
    {
        QPainter p(&picture);
        drawLogo(p, QRectF(24, 28, 64, 64));
        p.setPen(Theme::text);
        QFont big = app.font();
        big.setPointSizeF(big.pointSizeF() * 1.6);
        p.setFont(big);
        p.drawText(QRectF(108, 28, 300, 36), Qt::AlignLeft | Qt::AlignVCenter, app.applicationName());
        p.setPen(Theme::dim);
        p.setFont(app.font());
        p.drawText(QRectF(108, 64, 300, 24), Qt::AlignLeft | Qt::AlignVCenter, QApplication::translate("main", "Looking for encoders…"));
    }
    QSplashScreen splash(picture);
    splash.show();
    QEventLoop loop;
    std::thread search([&loop] {
        for (const XvContainerInfo &c : XvCatalog::containers())
            XvCatalog::encoders(XvTrackType::Video, c.id);
        QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
    });
    loop.exec();
    search.join();

    MainWindow window;
    window.show();
    splash.finish(&window);
    if (!parser.positionalArguments().isEmpty())
        window.addFiles(parser.positionalArguments());
    return app.exec();
}
