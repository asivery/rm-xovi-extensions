#include "messagebroker.h"
#include "XoviMessageBroker.h"
#include <QCoreApplication>
#include <QThread>
#include <algorithm>
#include <vector>
#include <cstring>

std::vector<XoviMessageBroker *> brokers;

void messagebroker::addBroadcastListener(XoviMessageBroker *ref) {
    // Cannot have more than one.
    if(std::find(brokers.begin(), brokers.end(), ref) == brokers.end()) {
        brokers.push_back(ref);
    }
}

void messagebroker::removeBroadcastListener(XoviMessageBroker *ref) {
    std::vector<XoviMessageBroker *>::iterator iter;
    if((iter = std::find(brokers.begin(), brokers.end(), ref)) != brokers.end()) {
        brokers.erase(iter);
    }
}


// Runs on the GUI thread, like the constructors and destructors that add and remove listeners: the list needs no
// lock. A listener may create or destroy others while it handles the signal (a QML file reloading itself, for
// instance), so the loop walks a copy and skips whatever is gone by the time its turn comes.
static char *deliver(const QString &qSignal, const QString &qValue) {
    int i = 0;
    QString returnValue;
    const std::vector<XoviMessageBroker *> listeners = brokers;
    for(XoviMessageBroker *ref : listeners) {
        if(std::find(brokers.begin(), brokers.end(), ref) == brokers.end()) continue;
        if(ref->getListeningFor().contains(qSignal)) {
            QVariant rawReturn;
            QMetaObject::invokeMethod(
                ref,
                "onSignalReceived",
                Qt::DirectConnection,
                Q_RETURN_ARG(QVariant, rawReturn),
                Q_ARG(QVariant, qSignal),
                Q_ARG(QVariant, qValue)
            );
            returnValue = rawReturn.toString();
            qDebug() << "[xovi-message-broker] Response for" << qSignal << ":" << qValue << " is " << returnValue;
            ++i;
        }
    }

    if(i == 1 && !returnValue.isEmpty()) {
        std::string stdRet = returnValue.toStdString();
        const char *data = stdRet.c_str();
        return strdup(data);
    }
    return NULL;
}

extern "C" char *broadcast(const char *signal, const char *value) {
    QString qSignal(signal), qValue(value);
    QCoreApplication *app = QCoreApplication::instance();
    if(app == nullptr || QThread::currentThread() == app->thread()) {
        return deliver(qSignal, qValue);
    }
    // Called from the pipe thread: the list of listeners belongs to the GUI thread, which other threads must
    // not read while it changes.
    char *result = NULL;
    QMetaObject::invokeMethod(app, [&]() { result = deliver(qSignal, qValue); }, Qt::BlockingQueuedConnection);
    return result;
}

extern "C" char *broadcastToNative(const char *signal, const char *value, int *countOfHits) {
    struct ExtensionMetadataIterator iter;
    struct XoviMetadataEntry *entry;
    Environment->createMetadataSearchingIterator(&iter, "xovi-message-broker$simpleSignal");
    char *ret = NULL;
    int i = 0;
    while((entry = Environment->nextFunctionMetadataEntry(&iter))) {
        if(strncmp(entry->value.s, signal, entry->value.sLength) == 0) {
            struct XoviMetadataEntry *versionMetadata = Environment->getMetadataEntryForFunction(
                iter.extensionName,
                iter.functionName,
                LP1_F_TYPE_EXPORT,
                "xovi-message-broker$version"
            );
            if(versionMetadata == NULL) {
                printf("[xovi-message-broker]: Version undefined for simpleSignal %s\n", signal);
                continue;
            }
            int version = versionMetadata->value.i;
            // Found. Invoke.
            if(version == 1) {
                if(ret != NULL) free(ret);
                ret = ((char *(*)(const char *)) iter.functionAddress)(value);
                ++i;
            }
        }
    }
    if(countOfHits) *countOfHits = i;
    return ret;
}
