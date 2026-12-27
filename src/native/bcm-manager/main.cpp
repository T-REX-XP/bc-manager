#include "applicationui.hpp"
#include <bb/cascades/Application>
#include <cstdio>
int main(int argc, char **argv) {
    bb::cascades::Application app(argc, argv);
    QCoreApplication::setOrganizationName("BlackCurrant");
    QCoreApplication::setApplicationName("BC Manager");
    try { ApplicationUI ui; return bb::cascades::Application::exec(); }
    catch (const bcm::Failure &failure) { fprintf(stderr, "%s\n", failure.message.toUtf8().constData()); return 1; }
}
