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

void GitRunner::run(const QString &workDir,
                    const QStringList &args,
                    Callback cb,
                    const QByteArray &stdinData,
                    bool reportProgress)
{
    auto *p = new QProcess(this);
    p->setProgram(QStringLiteral("git"));
    QStringList full{QStringLiteral("-c"), QStringLiteral("core.quotepath=false"),
                     QStringLiteral("-c"), QStringLiteral("color.ui=false")};
    for (const QString &host : std::as_const(s_credentialHosts)) {
        // An empty helper resets the helper list for this host only; git then asks GIT_ASKPASS.
        full << QStringLiteral("-c") << QStringLiteral("credential.https://%1.helper=").arg(host);
    }
    full += args;
    p->setArguments(full);
    if (!workDir.isEmpty())
        p->setWorkingDirectory(workDir);
    p->setProcessEnvironment(gitEnvironment());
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
}
