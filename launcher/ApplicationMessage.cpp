#include "ApplicationMessage.h"
#include <QtCompat.h>

#include <QJsonDocument>
#include <QJsonObject>

void ApplicationMessage::parse(const QByteArray & input) {
    // Text since the Qt 6 port; Qt's binary format as a fallback, for a message from a build
    // older than that (Qt 6 can't read it)
    auto doc = QJsonDocument::fromJson(input);
    if (doc.isNull())
    {
        doc = QtCompat::fromBinaryJson(input);
    }
    auto root = doc.object();

    command = root.value("command").toString();
    args.clear();

    auto parsedArgs = root.value("args").toObject();
    for(auto iter = parsedArgs.begin(); iter != parsedArgs.end(); iter++) {
        args[iter.key()] = iter.value().toString();
    }
}

QByteArray ApplicationMessage::serialize() {
    QJsonObject root;
    root.insert("command", command);
    QJsonObject outArgs;
    for (auto iter = args.begin(); iter != args.end(); iter++) {
        outArgs[iter.key()] = iter.value();
    }
    root.insert("args", outArgs);

    QJsonDocument out;
    out.setObject(root);
    return out.toJson(QJsonDocument::Compact);
}
