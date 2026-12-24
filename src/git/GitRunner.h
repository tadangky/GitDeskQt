#pragma once

#include <QHash>
#include <QObject>
#include <QStringList>
#include <functional>

class QProcess;

struct GitResult
{
    int exitCode = -1;
    QByteArray out;
    QByteArray err;

    bool ok() const { return exitCode == 0; }
    QString outText() const { return QString::fromUtf8(out); }
    QString errorText() const;
};

// Runs the git CLI asynchronously (one QProcess per command). The UI thread never blocks.
class GitRunner : public QObject
{
    Q_OBJECT
public:
    using Callback = std::function<void(const GitResult &)>;

    explicit GitRunner(QObject *parent = nullptr);

    // stdinData is written to git's stdin (e.g. for --pathspec-from-file=-).
    // When reportProgress is true, the last stderr line is emitted via progress().
    // `ownHelpers` keeps git's credential helpers for every host (see setCredentialHosts).
    // `env` is added to the environment. The process deletes itself when it ends: keep it in a QPointer.
    QProcess *run(const QString &workDir,
                  const QStringList &args,
                  Callback cb,
                  const QByteArray &stdinData = {},
                  bool reportProgress = false,
                  const QHash<QString, QString> &env = {},
                  bool ownHelpers = false);

    // Ends a command that is no longer needed (one that only reads); its callback gets a failed result.
    static void cancel(QProcess *process);

    int runningCount() const { return m_running; }

    // Hosts with a token kept by this app: git's own credential helpers are bypassed for them and
    // this executable answers git's credential prompts (GIT_ASKPASS) with the stored token.
    static void setCredentialHosts(const QStringList &hosts);

signals:
    void busyChanged(bool busy);
    void progress(const QString &line);

private:
    int m_running = 0;
};

// Joins paths with NUL for --pathspec-from-file=- --pathspec-file-nul.
QByteArray nulJoin(const QStringList &paths);
