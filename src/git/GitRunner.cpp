#include "git/GitRunner.h"

#include <QRegularExpression>
#include <QCoreApplication>
#include <QProcess>
#include <QProcessEnvironment>
#include <memory>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <tlhelp32.h>
#endif

// "Counting objects: 50% (2/4)", "remote: Compressing objects: …", "Total 3 (delta 0)…": progress, not the error.
static bool isProgressLine(const QString &line)
{
    static const QRegularExpression re(QStringLiteral(
        "^(remote: )?(Enumerating|Counting|Compressing|Writing|Receiving|Resolving|Unpacking|Total|Delta compression|"
        "Updating files|Checking out files|Filtering content)\\b"));
    return re.match(line).hasMatch();
}

QString GitResult::errorText() const
{
    QStringList kept;
    for (const QString &line : QString::fromUtf8(err).split(QRegularExpression(QStringLiteral("[\\r\\n]")), Qt::SkipEmptyParts))
        if (!isProgressLine(line.trimmed()) && line.trimmed() != QLatin1String("remote:"))
            kept << line;
    QString e = kept.join(QLatin1Char('\n')).trimmed();
    if (e.isEmpty())
        e = QString::fromUtf8(out).trimmed();
    if (e.isEmpty())
        e = QStringLiteral("git exited with code %1").arg(exitCode);
    return e;
}

QByteArray nulJoin(const QStringList &paths)
{
    QByteArray b;
    for (const QString &p : paths) {
        b += p.toUtf8();
        b += '\0';
    }
    return b;
}

#ifdef Q_OS_WIN
static quint64 creationTime(HANDLE process)
{
    FILETIME created{}, exited, kernel, user;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
        return 0;
    return (quint64(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

// Git for Windows puts a small launcher on the PATH (cmd\git.exe) that starts the real git and waits for it.
// Killing the launcher would leave git running.
static void killChildren(DWORD pid)
{
    const HANDLE parent = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!parent)
        return;
    const quint64 started = creationTime(parent);
    CloseHandle(parent);
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ParentProcessID != pid || _wcsicmp(entry.szExeFile, L"git.exe") != 0)
            continue;
        const HANDLE child = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!child)
            continue;
        if (started && creationTime(child) >= started) // process ids are reused: an older one is not our child
            TerminateProcess(child, 1);
        CloseHandle(child);
    }
    CloseHandle(snapshot);
}
#endif

void GitRunner::cancel(QProcess *process)
{
    if (!process || process->state() == QProcess::NotRunning)
        return;
#ifdef Q_OS_WIN
    killChildren(DWORD(process->processId()));
#endif
    process->kill();
}

static const QProcessEnvironment &gitEnvironment()
{
    static const QProcessEnvironment env = [] {
        QProcessEnvironment e = QProcessEnvironment::systemEnvironment();
        e.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0")); // never hang on a tty prompt
        e.insert(QStringLiteral("GIT_OPTIONAL_LOCKS"), QStringLiteral("0"));  // background status must not lock the index
        // Credential prompts are answered by this executable in askpass mode (see Hosting::runAskPass);
        // it only answers for https hosts that have a connected account.
        e.insert(QStringLiteral("GIT_ASKPASS"), QCoreApplication::applicationFilePath());
        e.insert(QStringLiteral("GITDESK_ASKPASS"), QStringLiteral("1"));
        e.remove(QStringLiteral("SSH_ASKPASS"));
        return e;
    }();
    return env;
}

static QStringList s_credentialHosts;

void GitRunner::setCredentialHosts(const QStringList &hosts)
{
    s_credentialHosts = hosts;
}

GitRunner::GitRunner(QObject *parent)
    : QObject(parent)
{
}

QProcess *GitRunner::run(const QString &workDir,
                         const QStringList &args,
                         Callback cb,
                         const QByteArray &stdinData,
                         bool reportProgress,
                         const QHash<QString, QString> &env,
                         bool ownHelpers)
{
    auto *p = new QProcess(this);
    p->setProgram(QStringLiteral("git"));
    QStringList full{QStringLiteral("-c"), QStringLiteral("core.quotepath=false"),
                     QStringLiteral("-c"), QStringLiteral("color.ui=false")};
    for (const QString &host : ownHelpers ? QStringList() : s_credentialHosts) {
        // An empty helper resets the helper list for this host only; git then asks GIT_ASKPASS.
        full << QStringLiteral("-c") << QStringLiteral("credential.https://%1.helper=").arg(host);
    }
    full += args;
    p->setArguments(full);
    if (!workDir.isEmpty())
        p->setWorkingDirectory(workDir);
    QProcessEnvironment environment = gitEnvironment();
    for (auto it = env.cbegin(); it != env.cend(); ++it)
        environment.insert(it.key(), it.value());
    p->setProcessEnvironment(environment);
#ifdef Q_OS_WIN
    p->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) {
        a->flags |= CREATE_NO_WINDOW;
    });
#endif

    auto errBuf = std::make_shared<QByteArray>();
    auto called = std::make_shared<bool>(false);

    auto done = [this, p, cb, called](const GitResult &r) {
        if (*called)
            return;
        *called = true;
        p->deleteLater();
        if (--m_running == 0)
            emit busyChanged(false);
        if (cb)
            cb(r);
    };

    connect(p, &QProcess::readyReadStandardError, this, [this, p, errBuf, reportProgress] {
        const QByteArray chunk = p->readAllStandardError();
        errBuf->append(chunk);
        if (!reportProgress)
            return;
        QByteArray norm = chunk;
        norm.replace('\r', '\n');
        const QList<QByteArray> lines = norm.split('\n');
        for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
            const QByteArray t = it->trimmed();
            if (!t.isEmpty()) {
                emit progress(QString::fromUtf8(t));
                break;
            }
        }
    });

    connect(p, &QProcess::finished, this, [p, errBuf, done](int code, QProcess::ExitStatus st) {
        GitResult r;
        r.exitCode = (st == QProcess::NormalExit) ? code : -1;
        r.out = p->readAllStandardOutput();
        errBuf->append(p->readAllStandardError());
        r.err = *errBuf;
        done(r);
    });

    connect(p, &QProcess::errorOccurred, this, [done](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        GitResult r;
        r.exitCode = -1;
        r.err = "Failed to start git. Is Git installed and on PATH?";
        done(r);
    });

    if (m_running++ == 0)
        emit busyChanged(true);

    p->start();
    if (!stdinData.isEmpty())
        p->write(stdinData);
    p->closeWriteChannel();
    return p;
}
