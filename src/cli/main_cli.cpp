#include <QCoreApplication>

#include "buildinfo.h"
#include "CliRunner.h"

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("owzx-cli"));
    // The authoritative generated version (OWZX_VERSION -> buildinfo.h): the
    // CLI, the GUI, the update comparison and the bundle identity share one
    // value; release builds are injected with the release tag by
    // mac-release.yml, dev builds keep the in-tree default.
    app.setApplicationVersion(QString::fromLatin1(OWZX_VERSION));

    CliRunner runner(&app);
    return runner.run();
}
