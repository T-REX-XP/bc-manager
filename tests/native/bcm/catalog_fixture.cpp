#include "catalog.hpp"
#include <cstdio>
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        QStringList args = app.arguments();
        if (args.size() == 3 && args[1] == "failure-log") {
            bcm::run("/bin/sh", QStringList() << "-c" << "echo 'Error: fixture failure'; exit 7", QByteArray(), 10000, args[2]);
        } else if (args.size() == 3 && args[1] == "registry") {
            QList<bcm::RegistryAddon> addons = bcm::parseRegistry(bcm::readFile(args[2], 512 * 1024));
            foreach (bcm::RegistryAddon addon, addons)
                printf("%s\t%s\t%s\n", addon.id.toUtf8().constData(), addon.state.toUtf8().constData(), addon.icon.toUtf8().constData());
        } else if (args.size() == 4 && args[1] == "registry-order") {
            const QList<bcm::RegistryAddon> addons = bcm::parseRegistry(bcm::readFile(args[2], 512 * 1024));
            QStringList order;
            foreach (bcm::RegistryAddon addon, bcm::communityInstallOrder(addons, args[3])) order << addon.id;
            printf("%s\n", order.join(",").toUtf8().constData());
        } else if (args.size() == 3 && args[1] == "application-bar") {
            printf("%s\n", bcm::inspectApplicationBAR(args[2]).toUtf8().constData());
        } else if (args.size() == 4 && args[1] == "authors") {
            bcm::Catalog c = bcm::parseCatalog(bcm::readFile(args[2], 1048576), bcm::readFile(args[3], 16384));
            foreach (bcm::Package p, c.packages) printf("%s\t%s\n", p.name.toUtf8().constData(), p.author.toUtf8().constData());
        } else if (args.size() == 4 && args[1] == "dependencies") {
            bcm::Catalog c = bcm::parseCatalog(bcm::readFile(args[2], 1048576), bcm::readFile(args[3], 16384));
            foreach (bcm::Package p, c.packages) printf("%s\t%s\n", p.name.toUtf8().constData(), bcm::dependencySummary(c, p).join("; ").toUtf8().constData());
        } else if (args.size() >= 4 && args[1] == "selection") {
            bcm::Catalog c = bcm::parseCatalog(bcm::readFile(args[2], 1048576), bcm::readFile(args[3], 16384));
            QStringList names;
            foreach (bcm::Package p, bcm::selectPackages(c, args.mid(4))) names << p.name + ":" + p.version;
            printf("%s\n", names.join(",").toUtf8().constData());
        } else if (args.size() == 4 && args[1] == "catalog") {
            bcm::Catalog c = bcm::parseCatalog(bcm::readFile(args[2], 1048576), bcm::readFile(args[3], 16384));
            printf("%s %d %d\n", c.version.toUtf8().constData(), c.sequence, c.packages.size());
        } else if (args.size() == 5 && args[1] == "reuse") {
            QString id; QMap<QString, int> modes; QStringList suspended;
            bcm::Entries incoming = bcm::readArchive(args[2], &id, &modes);
            bcm::Entries installed = bcm::readArchive(args[3], &id);
            bcm::Entries prepared = bcm::prepareReuse(incoming, installed, &suspended);
            bcm::writeArchive(args[4], prepared, modes);
            printf("%s\n", suspended.join(",").toUtf8().constData());
        } else if (args.size() >= 3 && args[1] == "archive") {
            QString id; QMap<QString, int> modes;
            bcm::Entries entries = bcm::readArchive(args[2], &id, &modes);
            if (args.size() == 4) bcm::writeArchive(args[3], entries, modes);
            printf("%s %d\n", id.toUtf8().constData(), entries.size());
        } else return 2;
        return 0;
    } catch (const bcm::Failure &f) { fprintf(stderr, "%s\n", f.message.toUtf8().constData()); return 1; }
}
