#include <bb/cascades/AbstractPane>
#include <bb/cascades/Application>
#include <bb/cascades/QmlDocument>

int main(int argc, char **argv)
{
    bb::cascades::Application app(argc, argv);
    bb::cascades::QmlDocument *document = bb::cascades::QmlDocument::create("asset:///main.qml").parent(&app);
    bb::cascades::AbstractPane *page = document->createRootObject<bb::cascades::AbstractPane>();
    if (!page) return 1;
    app.setScene(page);
    return app.exec();
}
