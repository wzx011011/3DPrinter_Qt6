#pragma once
#include <QObject>
#include <QVariantList>
#include <QString>
#include <QStringList>

class ProjectService;
class UndoRedoManager;

class ProjectViewModel : public QObject
{
  Q_OBJECT
  Q_PROPERTY(bool hasWritableProjectPath READ hasWritableProjectPath NOTIFY projectChanged)
  Q_PROPERTY(QString currentProjectPath READ currentProjectPath NOTIFY projectChanged)
  Q_PROPERTY(bool isDirty READ isDirty NOTIFY dirtyChanged)
  Q_PROPERTY(bool modelDirty READ modelDirty NOTIFY dirtyChanged)
  Q_PROPERTY(QString windowTitle READ windowTitle NOTIFY windowTitleChanged)
  Q_PROPERTY(QVariantList fileTree READ fileTree NOTIFY projectChanged)
  Q_PROPERTY(QString selectedFile READ selectedFile NOTIFY selectionChanged)
  Q_PROPERTY(QStringList recentProjects READ recentProjects NOTIFY recentChanged)

public:
  explicit ProjectViewModel(QObject *parent = nullptr);

  /// Phase 241 (PAGE-02): inject the project data service so the file tree /
  /// details read the REAL loaded project (plates + object source modules)
  /// instead of a hardcoded list. Without a service the tree renders the
  /// honest empty state when no project path is set.
  void setProjectService(ProjectService *projectService);

  bool hasWritableProjectPath() const;
  QString currentProjectPath() const { return m_currentProjectPath; }
  bool isDirty() const { return m_isDirty; }
  /// Flush the coalesced model comparison before an irreversible action.
  Q_INVOKABLE bool hasUnsavedChanges();
  bool modelDirty() const { return m_modelDirty; }
  QString windowTitle() const;
  /// New project keeping preset edits (pin KEEP): reset model baseline only.
  void newProjectKeepingPresets();
  QVariantList fileTree() const;

  // Individual item accessors - use these from QML to avoid Qt6 V4 VariantAssociationObject crash
  Q_INVOKABLE int fileTreeCount() const;
  Q_INVOKABLE QString fileTreeName(int i) const;
  Q_INVOKABLE bool fileTreeIsDir(int i) const;
  Q_INVOKABLE int fileTreeDepth(int i) const;

  /// Phase 241 (PAGE-02): QFileInfo-derived details for the properties panel
  /// (upstream ProjectPage-style metadata). Empty strings when no project.
  Q_INVOKABLE QString projectFileSizeText() const;
  Q_INVOKABLE QString projectLastModifiedText() const;

  QString selectedFile() const { return m_selectedFile; }
  QStringList recentProjects() const { return m_recentProjects; }

signals:
  void projectChanged();
  void dirtyChanged();
  void windowTitleChanged();
  void selectionChanged();
  void recentChanged();

public:
  // C++ commit hooks only. The shell and AI must go through the router:
  // these methods do not load, save or clear the underlying document.
  void newProject();
  void openProject(const QString &path);
  /// Crash-recovery restore: the recovered snapshot is NOT a saved project —
  /// drop the project identity (back to Untitled), forget the recovery file
  /// if it leaked into the recents list, and latch dirty so the user is
  /// pushed to choose where to save.
  void adoptRecoveredProject(const QString &recoveryPath);
  void saveProject();
  void saveProjectAs(const QString &path);
  void importModel(const QStringList &paths);

public slots:
  void selectFile(const QString &path);
  void clearRecentProjects();

public:
  /// v5.16 (PLATE-05): real edit flows (object/plate/config mutations via
  /// ProjectService::projectChanged) mark the project dirty; the guard
  /// dialogs and title indicator consume it. Loading does NOT mark dirty.
  ///
  /// Model and preset fingerprints are compared against the last committed
  /// document. Undoing to the baseline clears the corresponding dirty bit.
  void markDirty();
  /// (Removed: dirty derivation is fingerprint-based, no undo-stack wiring.)
  /// Presets dimension feed (BackendContext forwards a fingerprint of the
  /// merged preset values). Dirty while the current fingerprint differs
  /// from the saved baseline — further edits of an already-dirty preset
  /// re-dirty correctly (the old boolean suppression could not).
  void setPresetsFingerprint(quint64 fingerprint);
  bool presetsDirty() const { return m_hasPresetsBaseline && m_presetsFingerprint != m_savedPresetsFingerprint; }
  /// AU-dirty review: apply a save baseline captured at dispatch time
  /// (async race: edits during the write must stay dirty).
  void applySavedBaseline(quint64 modelFingerprint, quint64 presetsFingerprint);
  /// Bookkeeping only (identity + recents), no baseline reset — the async
  /// completion path pairs this with applySavedBaseline.
  void noteSavedToPath(const QString &path);
  /// Phase 241 (PAGE-02): rebuild the resource tree from the live project
  /// service state. Called by the QML page on projectChanged and after
  /// object-level edits so the tree does not go stale.
  Q_INVOKABLE void refreshFileTree();

private:
  void setDocumentPath(const QString &path);
  void persistRecentProjects();

  struct FileEntry
  {
    QString name;
    bool isDir;
    int depth;
  };
  QList<FileEntry> m_fileEntries;
  QString m_currentProjectPath;
  bool m_isDirty = false;
  bool m_modelDirty = false;
  // AU-dirty derivation state: saved light fingerprint + coalesced recompute.
  quint64 m_savedFingerprint = 0;
  bool m_hasSavedFingerprint = false;
  bool m_latchDirty = false;  ///< pre-baseline fallback (no service/baseline yet)
  bool m_dirtyCheckPending = false;
  quint64 m_presetsFingerprint = 0;
  quint64 m_savedPresetsFingerprint = 0;
  bool m_hasPresetsBaseline = false;
  void recomputeDirty();
  void resetDirtyBaseline();
  QString m_selectedFile;
  QStringList m_recentProjects;
  ProjectService *m_projectService = nullptr;
};
