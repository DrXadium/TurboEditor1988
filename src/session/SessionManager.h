// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QObject>
#include <QStringList>
#include <QUrl>
#include <QVector>
#include <functional>
#include <QDateTime>

// Named session manager: snapshots "which files were open, where the cursor
// was, which tab was active" into ~/.config/<app>/sessions/<name>.json so a
// later run can restore the same working set.
// Directory layout is injected (setSessionsDir) so tests use a temp dir.
class SessionManager : public QObject
{
    Q_OBJECT
public:
    struct Entry {
        QUrl fileUrl;
        int line = 0;
        int column = 0;
        int activeIndex = 0;
        // Untitled buffers (2026-11-29): a fileless tab carries its text here
        // so a relaunch can reopen it as an Untitled tab. Empty for every
        // file-backed entry, and the key is additive in the JSON - a session
        // file written before this field existed restores with bufferText empty.
        QString bufferText;
    };

    explicit SessionManager(QObject* parent = nullptr);

    void setSessionsDir(const QString& dir);
    QString sessionsDir() const;

    // Session ownership (2026-11-29): only the socket-owning instance writes the
    // store. A stray window that failed to listen() sets this false and becomes
    // read-only - takeSnapshot/saveSession no-op - so it can never clobber the
    // primary's real tab set (the fold_demo regression). Defaults to TRUE so an
    // ordinary single-instance run writes as before.
    void setSessionOwner(bool owner);
    bool isSessionOwner() const;

    void setEntries(const QVector<Entry>& entries);
    QVector<Entry> entries() const;

    // Live tab-set provider (bug 2026-11-28). The writer consults this at SAVE
    // time so every snapshot reflects the files that are open RIGHT NOW, not a
    // copy frozen at restore / Session > Save. main.cpp points it at
    // collectSessionEntries, which is the single source of "what is open".
    using EntryProvider = std::function<QVector<Entry>()>;
    void setEntryProvider(EntryProvider provider);
    // Returns the live set when a provider is wired, else the stored entries.
    QVector<Entry> collectFromProvider() const;

    void saveSession(const QString& name);
    bool restoreSession(const QString& name);
    // Autosave round: write a timestamped snapshot "auto-YYYYMMDD-HHMMSS.json"
    // through the normal session path (so it restores like a named session).
    // The clock is injectable for tests; defaults to now. Returns the snapshot
    // name (without ".json"), or an empty string if the write failed.
    QString takeSnapshot(const QDateTime& when = QDateTime());
    QString lastSession() const;
    QStringList sessionNames() const;

private:
    QString filePathFor(const QString& name) const;
    void setLastSession(const QString& name);
    // Autosave round: enforce keep-last-10 on auto- snapshots only.
    void pruneAutoSnapshots();

    QString m_dir;
    bool m_sessionOwner = true;
    QVector<Entry> m_entries;
    EntryProvider m_entryProvider;
};
