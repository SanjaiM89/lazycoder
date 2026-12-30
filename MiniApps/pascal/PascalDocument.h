#pragma once

#include "PascalTypes.h"

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QVector>

namespace lazycoder::pascal {

class PascalDocument : public QObject {
    Q_OBJECT
public:
    explicit PascalDocument(QObject* parent = nullptr);

    struct Stats {
        int rooms = 0;
        int walls = 0;
        int doors = 0;
        int windows = 0;
        int items = 0;
        int levels = 0;
        int trees = 0;
        int stairs = 0;
        double floorArea = 0.0;
        double wallLength = 0.0;
    };

    void reset();
    void setScene(const PascalSceneData& scene, bool recordUndo = false);

    const PascalSceneData& scene() const { return scene_; }
    PascalSceneData& scene() { return scene_; }
    const QVector<PascalNode>& nodes() const { return scene_.nodes; }
    const QVector<PascalLevel>& levels() const { return scene_.levels; }
    const PascalEnvironment& environment() const { return scene_.environment; }
    const PascalGeoLocation& location() const { return scene_.location; }
    const PascalLevel& activeLevel() const;
    QString activeLevelId() const;
    int activeLevelIndex() const { return scene_.activeLevel; }

    QString addNode(PascalNode node, bool recordUndo = true);
    bool updateNode(const PascalNode& node, bool recordUndo = true);
    bool removeNode(const QString& id, bool recordUndo = true);
    QString duplicateNode(const QString& id);
    const PascalNode* node(const QString& id) const;
    PascalNode* node(const QString& id);
    const PascalNode* selectedNode() const;
    QString selectedId() const { return selectedId_; }
    void selectNode(const QString& id);
    void clearSelection();
    QVector<PascalNode> nodesOfType(PascalNodeType type) const;
    QVector<PascalNode> nodesOnActiveLevel() const;

    QString addLevel(const QString& name, double elevation, double height = 3.0);
    void setActiveLevel(int index);
    bool removeLevel(int index);
    void setLevelVisible(int index, bool visible);
    void setLevelName(int index, const QString& name);
    void setEnvironment(const PascalEnvironment& env, bool recordUndo = true);
    void setLocation(const PascalGeoLocation& location, bool recordUndo = true);

    bool undo();
    bool redo();
    bool canUndo() const { return !undoStack_.isEmpty(); }
    bool canRedo() const { return !redoStack_.isEmpty(); }
    void pushUndo(const QString& label = QString());
    void clearHistory();

    QJsonObject toJson() const;
    bool fromJson(const QJsonObject& object, QString* error = nullptr);
    bool saveToFile(const QString& path, QString* error = nullptr) const;
    bool loadFromFile(const QString& path, QString* error = nullptr);

    QString exportObj() const;
    QString exportSvg() const;
    QString summaryText() const;
    Stats stats() const;
    QString nextId(const QString& prefix) const;

signals:
    void changed();
    void selectionChanged();
    void historyChanged();

private:
    void emitAll();
    PascalSceneData scene_;
    QString selectedId_;
    QVector<PascalSceneData> undoStack_;
    QVector<PascalSceneData> redoStack_;
};

} // namespace lazycoder::pascal
