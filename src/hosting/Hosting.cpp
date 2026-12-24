#include "hosting/Hosting.h"

#include "git/GitRunner.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#if __has_include(<qt6keychain/keychain.h>)
#  include <qt6keychain/keychain.h>
#else
#  include <keychain.h> // built from source (FetchContent)
#endif

#include <algorithm>
#include <cstdio>
#include <memory>
#include <utility>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

static const QString kKeychainService = QStringLiteral("GitDesk Qt");

// Windows Credential Manager ignores the service name, so the key carries an app prefix.
static QString keychainKey(const Account &a)
{
    return QStringLiteral("GitDeskQt:") + a.id();
}

// ───────────────────────────── Account ─────────────────────────────

QString Account::id() const
{
    return QStringLiteral("%1:%2:%3").arg(kind == GitHub ? QStringLiteral("github") : QStringLiteral("gitlab"), host, login);
}

QString Account::kindName() const
{
    return kind == GitHub ? QStringLiteral("GitHub") : QStringLiteral("GitLab");
}

QString Account::apiBase() const
{
    if (kind == GitHub)
        return host.compare(QLatin1String("github.com"), Qt::CaseInsensitive) == 0 ? QStringLiteral("https://api.github.com")
                                                                                    : webBase() + QStringLiteral("/api/v3");
    return webBase() + QStringLiteral("/api/v4");
}

QString Account::webBase() const
{
    return QStringLiteral("https://") + host;
}

QString Account::gitUsername() const
{
    return login;
}

QString Account::displayName() const
{
    return QStringLiteral("%1 @ %2").arg(login, host);
}

// ───────────────────────────── RemoteUrl ─────────────────────────────

RemoteUrl RemoteUrl::parse(const QString &raw)
{
    RemoteUrl r;
    const QString url = raw.trimmed();
    static const QRegularExpression schemeRe(QStringLiteral("^[A-Za-z][A-Za-z0-9+.-]*://"));
    static const QRegularExpression scpRe(QStringLiteral("^(?:[^@/]+@)?([^:/]{2,}):(.+)$"));
    if (schemeRe.match(url).hasMatch()) {
        const QUrl u(url);
        r.host = u.host().toLower();
        r.path = u.path();
    } else if (const auto m = scpRe.match(url); m.hasMatch()) {
        r.host = m.captured(1).toLower();
        r.path = m.captured(2);
    }
    while (r.path.startsWith(QLatin1Char('/')))
        r.path.remove(0, 1);
    while (r.path.endsWith(QLatin1Char('/')))
        r.path.chop(1);
    if (r.path.endsWith(QLatin1String(".git")))
        r.path.chop(4);
    return r;
}

// ───────────────────────────── git's saved sign-ins ─────────────────────────────

struct GitSignIn
{
    QString user;
    QString token;
};

// Asks git's credential helpers for the sign-in they have for a host. Never opens a login window or prompt.
// An empty token means there is none.
static void readGitSignIn(const QString &host, const QString &user, std::function<void(GitSignIn)> cb)
{
    // The answer is written line by line: a line break in a value would add a field of its own.
    static const QRegularExpression hostRe(QStringLiteral("\\A[A-Za-z0-9.-]+\\z"));
    if (!hostRe.match(host).hasMatch() || user.contains(QLatin1Char('\n')) || user.contains(QChar(0))) {
        cb({});
        return;
    }
    static QPointer<GitRunner> git;
    if (!git)
        git = new GitRunner(qApp);
    QByteArray query = "protocol=https\nhost=" + host.toUtf8() + '\n';
    if (!user.isEmpty())
        query += "username=" + user.toUtf8() + '\n';
    query += '\n';
    const QHash<QString, QString> env{{QStringLiteral("GCM_INTERACTIVE"), QStringLiteral("never")},
                                      {QStringLiteral("GIT_ASKPASS"), QString()}}; // empty: no fallback prompt
    QPointer<QProcess> process = git->run(
        QString(), {QStringLiteral("-c"), QStringLiteral("core.askPass="), QStringLiteral("credential"), QStringLiteral("fill")},
        [cb](const GitResult &r) {
            GitSignIn s;
            if (r.ok())
                for (const QByteArray &raw : r.out.split('\n')) {
                    const QString line = QString::fromUtf8(raw.endsWith('\r') ? raw.chopped(1) : raw);
                    if (line.startsWith(QLatin1String("username=")))
                        s.user = line.mid(9);
                    else if (line.startsWith(QLatin1String("password=")))
                        s.token = line.mid(9);
                }
            cb(s);
        },
        query, false, env, true);
    QTimer::singleShot(20000, git, [process] { GitRunner::cancel(process); });
}

// ───────────────────────────── AccountStore ─────────────────────────────

AccountStore &AccountStore::instance()
{
    static AccountStore store;
    return store;
}

AccountStore::AccountStore()
{
    load();
}

void AccountStore::load()
{
    m_accounts.clear();
    QSettings s;
    const int n = s.beginReadArray(QStringLiteral("accounts"));
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        Account a;
        a.kind = s.value(QStringLiteral("kind")).toString() == QLatin1String("gitlab") ? Account::GitLab : Account::GitHub;
        a.host = s.value(QStringLiteral("host")).toString();
        a.login = s.value(QStringLiteral("login")).toString();
        a.name = s.value(QStringLiteral("name")).toString();
        a.fromGit = s.value(QStringLiteral("fromGit")).toBool();
        a.gitUser = s.value(QStringLiteral("gitUser")).toString();
        if (!a.host.isEmpty() && !a.login.isEmpty())
            m_accounts.append(a);
    }
    s.endArray();
}

void AccountStore::save() const
{
    QSettings s;
    s.remove(QStringLiteral("accounts"));
    s.beginWriteArray(QStringLiteral("accounts"), int(m_accounts.size()));
    for (int i = 0; i < m_accounts.size(); ++i) {
        const Account &a = m_accounts[i];
        s.setArrayIndex(i);
        s.setValue(QStringLiteral("kind"), a.kind == Account::GitLab ? QStringLiteral("gitlab") : QStringLiteral("github"));
        s.setValue(QStringLiteral("host"), a.host);
        s.setValue(QStringLiteral("login"), a.login);
        s.setValue(QStringLiteral("name"), a.name);
        if (a.fromGit) {
            s.setValue(QStringLiteral("fromGit"), true);
            s.setValue(QStringLiteral("gitUser"), a.gitUser);
        }
    }
    s.endArray();
}

const Account *AccountStore::forHost(const QString &host) const
{
    for (const Account &a : m_accounts)
        if (a.host.compare(host, Qt::CaseInsensitive) == 0)
            return &a;
    return nullptr;
}

QStringList AccountStore::tokenHosts() const
{
    QStringList h;
    for (const Account &a : m_accounts)
        if (!a.fromGit && !h.contains(a.host, Qt::CaseInsensitive))
            h << a.host;
    return h;
}

// Hosts whose account the user removed: not connected again on our own.
static const QString kRemovedHosts = QStringLiteral("accountsRemovedHosts");

QStringList AccountStore::discoverableHosts() const
{
    QStringList found{QStringLiteral("github.com"), QStringLiteral("gitlab.com")};
    static const QRegularExpression urlRe(QStringLiteral("^\\s*url\\s*=\\s*\"?([^\"\\r\\n]+)"), QRegularExpression::MultilineOption);
    QSettings s;
    for (const QString &repo : s.value(QStringLiteral("repositories")).toStringList()) {
        QFile config(repo + QStringLiteral("/.git/config"));
        if (!config.open(QIODevice::ReadOnly))
            continue;
        const QString text = QString::fromUtf8(config.read(1024 * 1024));
        for (auto it = urlRe.globalMatch(text); it.hasNext();)
            found << RemoteUrl::parse(it.next().captured(1)).host;
    }
    const QStringList removed = s.value(kRemovedHosts).toStringList();
    QStringList hosts;
    for (const QString &h : std::as_const(found))
        // Other servers (Azure DevOps, Bitbucket, …) have another API: never send their sign-in there.
        if ((h.contains(QLatin1String("github")) || h.contains(QLatin1String("gitlab"))) && !hosts.contains(h)
            && !removed.contains(h) && !forHost(h))
            hosts << h;
    return hosts;
}

void AccountStore::checkGitSignIn(Account::Kind kind, const QString &host, std::function<void(Account, bool, QString)> cb)
{
    readGitSignIn(host, QString(), [kind, host, cb](const GitSignIn &s) {
        if (s.token.isEmpty()) {
            cb({}, false, tr("Git has no saved sign-in for %1.").arg(host));
            return;
        }
        HostingApi::instance().verify(kind, host, s.token, [s, cb](Account a, const QString &err) {
            a.fromGit = true;
            a.gitUser = s.user;
            cb(a, true, err);
        });
    });
}

void AccountStore::addFromGit(Account::Kind kind, const QString &host, std::function<void(QString)> cb)
{
    checkGitSignIn(kind, host, [this, cb](const Account &a, bool, const QString &err) {
        if (err.isEmpty())
            add(a, QString(), cb);
        else
            cb(err);
    });
}

void AccountStore::discover(std::function<void(QString)> cb)
{
    m_discoverCallbacks.append(std::move(cb));
    if (m_discoverCallbacks.size() > 1)
        return; // already looking
    const QStringList hosts = discoverableHosts();
    auto left = std::make_shared<qsizetype>(hosts.size() + 1);
    auto problems = std::make_shared<QStringList>();
    auto finished = [this, left, problems] {
        if (--*left > 0)
            return;
        const auto callbacks = std::exchange(m_discoverCallbacks, {});
        for (const auto &callback : callbacks)
            callback(problems->join(QLatin1Char('\n')));
    };
    for (const QString &host : hosts)
        checkGitSignIn(host.contains(QLatin1String("gitlab")) ? Account::GitLab : Account::GitHub, host,
                       [this, host, problems, finished](const Account &a, bool found, const QString &err) {
                           if (err.isEmpty() && !forHost(host)) // not connected by hand in the meantime
                               add(a, QString(), [](const QString &) {});
                           else if (found && !err.isEmpty())
                               problems->append(QStringLiteral("%1: %2").arg(host, err));
                           finished();
                       });
    QTimer::singleShot(0, this, finished); // always answer asynchronously
}

void AccountStore::add(const Account &account, const QString &token, std::function<void(QString)> cb)
{
    auto store = [this, account] {
        // One account per host: git can only be given one identity for it. Also drops the token the app
        // kept for this account when git's sign-in takes over.
        const QList<Account> old = m_accounts;
        for (const Account &a : old)
            if (a.host.compare(account.host, Qt::CaseInsensitive) == 0
                && (a.id() != account.id() || (account.fromGit && !a.fromGit)))
                remove(a);
        bool replaced = false;
        for (Account &a : m_accounts)
            if (a.id() == account.id()) {
                a = account;
                replaced = true;
            }
        if (!replaced)
            m_accounts.append(account);
        save();
        QSettings s;
        QStringList removed = s.value(kRemovedHosts).toStringList();
        if (removed.removeAll(account.host) > 0)
            s.setValue(kRemovedHosts, removed);
        emit changed();
    };
    if (account.fromGit) {
        store();
        cb(QString());
        return;
    }
    auto *job = new QKeychain::WritePasswordJob(kKeychainService);
    job->setAutoDelete(true);
    job->setKey(keychainKey(account));
    job->setTextData(token);
    connect(job, &QKeychain::Job::finished, this, [store, cb](QKeychain::Job *j) {
        if (j->error() != QKeychain::NoError) {
            cb(tr("Could not save the token in the system credential store: %1").arg(j->errorString()));
            return;
        }
        store();
        cb(QString());
    });
    job->start();
}

void AccountStore::remove(const Account &account)
{
    if (!account.fromGit) { // git's own sign-in is left alone
        auto *job = new QKeychain::DeletePasswordJob(kKeychainService);
        job->setAutoDelete(true);
        job->setKey(keychainKey(account));
        job->start();
    }
    QSettings s;
    QStringList removed = s.value(kRemovedHosts).toStringList();
    if (!removed.contains(account.host)) {
        removed << account.host;
        s.setValue(kRemovedHosts, removed);
    }
    const QString id = account.id();
    m_accounts.erase(std::remove_if(m_accounts.begin(), m_accounts.end(), [&](const Account &a) { return a.id() == id; }),
                     m_accounts.end());
    save();
    emit changed();
}

void AccountStore::token(const Account &account, std::function<void(QString, QString)> cb) const
{
    if (account.fromGit) {
        readGitSignIn(account.host, account.gitUser, [cb, host = account.host](const GitSignIn &s) {
            cb(s.token, s.token.isEmpty() ? tr("Git has no saved sign-in for %1.").arg(host) : QString());
        });
        return;
    }
    auto *job = new QKeychain::ReadPasswordJob(kKeychainService);
    job->setAutoDelete(true);
    job->setKey(keychainKey(account));
    connect(job, &QKeychain::Job::finished, this, [cb](QKeychain::Job *j) {
        auto *rj = static_cast<QKeychain::ReadPasswordJob *>(j);
        if (rj->error() != QKeychain::NoError)
            cb(QString(), tr("Could not read the token from the system credential store: %1").arg(rj->errorString()));
        else
            cb(rj->textData(), QString());
    });
    job->start();
}

// ───────────────────────────── HostingApi ─────────────────────────────

namespace {

QString jsonError(const QJsonDocument &doc)
{
    const QJsonObject o = doc.object();
    QStringList parts;
    const QJsonValue msg = o.value(QStringLiteral("message"));
    if (msg.isString())
        parts << msg.toString();
    else if (msg.isObject() || msg.isArray()) // GitLab validation errors
        parts << QString::fromUtf8(QJsonDocument(msg.isObject() ? QJsonDocument(msg.toObject()) : QJsonDocument(msg.toArray()))
                                       .toJson(QJsonDocument::Compact));
    const QJsonValue err = o.value(QStringLiteral("error"));
    if (err.isString())
        parts << err.toString();
    for (const QJsonValue &e : o.value(QStringLiteral("errors")).toArray()) // GitHub validation errors
        if (e.isObject() && e.toObject().contains(QStringLiteral("message")))
            parts << e.toObject().value(QStringLiteral("message")).toString();
    return parts.join(QStringLiteral(" — "));
}

void onJson(QNetworkReply *reply, QObject *ctx, std::function<void(QJsonDocument, QString)> cb)
{
    QObject::connect(reply, &QNetworkReply::finished, ctx, [reply, cb] {
        reply->deleteLater();
        const QByteArray data = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QJsonDocument doc = QJsonDocument::fromJson(data);
        if (reply->error() != QNetworkReply::NoError || status >= 400) {
            QString msg;
            if (status == 401)
                msg = QCoreApplication::translate("HostingApi", "The token was rejected (wrong, expired or revoked).");
            else if (status == 403)
                msg = QCoreApplication::translate("HostingApi", "Access denied. Check the token's scopes/permissions.");
            const QString detail = jsonError(doc);
            if (!detail.isEmpty())
                msg = msg.isEmpty() ? detail : msg + QLatin1Char('\n') + detail;
            if (msg.isEmpty())
                msg = reply->errorString();
            cb(QJsonDocument(), msg);
            return;
        }
        cb(doc, QString());
    });
}

HostedRepo githubRepo(const QJsonObject &o)
{
    HostedRepo r;
    r.fullName = o.value(QStringLiteral("full_name")).toString();
    r.cloneUrl = o.value(QStringLiteral("clone_url")).toString();
    r.webUrl = o.value(QStringLiteral("html_url")).toString();
    r.description = o.value(QStringLiteral("description")).toString();
    r.isPrivate = o.value(QStringLiteral("private")).toBool();
    return r;
}

HostedRepo gitlabRepo(const QJsonObject &o)
{
    HostedRepo r;
    r.fullName = o.value(QStringLiteral("path_with_namespace")).toString();
    r.cloneUrl = o.value(QStringLiteral("http_url_to_repo")).toString();
    r.webUrl = o.value(QStringLiteral("web_url")).toString();
    r.description = o.value(QStringLiteral("description")).toString();
    r.isPrivate = o.value(QStringLiteral("visibility")).toString() != QLatin1String("public");
    return r;
}

// Only https clone URLs on the account's own host are accepted from the API.
bool trustedCloneUrl(const Account &a, const QString &url)
{
    const QUrl u(url);
    return u.scheme() == QLatin1String("https") && u.host().compare(a.host, Qt::CaseInsensitive) == 0;
}

} // namespace

HostingApi &HostingApi::instance()
{
    static HostingApi api;
    return api;
}

HostingApi::HostingApi()
    : m_net(new QNetworkAccessManager(this))
{
    // Never send the token to another host or downgrade to http on redirects.
    m_net->setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
}

QNetworkReply *HostingApi::request(const QString &method, const QString &url, const QString &token, const QByteArray &body)
{
    QNetworkRequest req{QUrl(url)};
    req.setRawHeader("Authorization", "Bearer " + token.toUtf8());
    req.setRawHeader("Accept", "application/json");
    req.setRawHeader("User-Agent", "GitDesk-Qt");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    req.setTransferTimeout(30000);
    if (!body.isEmpty())
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    return m_net->sendCustomRequest(req, method.toUtf8(), body);
}

void HostingApi::verify(Account::Kind kind, const QString &host, const QString &token, std::function<void(Account, QString)> cb)
{
    Account probe;
    probe.kind = kind;
    probe.host = host;
    onJson(request(QStringLiteral("GET"), probe.apiBase() + QStringLiteral("/user"), token), this,
           [probe, cb](const QJsonDocument &doc, const QString &err) {
               if (!err.isEmpty()) {
                   cb(Account(), err);
                   return;
               }
               Account a = probe;
               const QJsonObject o = doc.object();
               a.login = o.value(probe.kind == Account::GitHub ? QStringLiteral("login") : QStringLiteral("username")).toString();
               a.name = o.value(QStringLiteral("name")).toString();
               if (a.login.isEmpty())
                   cb(Account(), QCoreApplication::translate("HostingApi", "Unexpected answer from %1.").arg(probe.host));
               else
                   cb(a, QString());
           });
}

void HostingApi::commitIdentity(const Account &account, std::function<void(QString, QString)> cb)
{
    AccountStore::instance().token(account, [this, account, cb](const QString &token, const QString &err) {
        if (!err.isEmpty()) {
            cb({}, {});
            return;
        }
        onJson(request(QStringLiteral("GET"), account.apiBase() + QStringLiteral("/user"), token), this,
               [account, cb](const QJsonDocument &doc, const QString &) { // an error leaves the document empty
                   const QString name = doc.object().value(QStringLiteral("name")).toString().trimmed();
                   cb(name.isEmpty() ? account.login : name, Hosting::commitEmail(account, doc.object()));
               });
    });
}

void HostingApi::listRepos(const Account &account, std::function<void(QList<HostedRepo>, QString)> cb)
{
    AccountStore::instance().token(account, [this, account, cb](const QString &token, const QString &err) {
        if (!err.isEmpty()) {
            cb({}, err);
            return;
        }
        listPage(account, token, 1, {}, cb);
    });
}

void HostingApi::listPage(const Account &account, const QString &token, int page, QList<HostedRepo> acc,
                          std::function<void(QList<HostedRepo>, QString)> cb)
{
    static constexpr int kPerPage = 100;
    static constexpr int kMaxPages = 10;
    QUrl url;
    QUrlQuery q;
    if (account.kind == Account::GitHub) {
        url = QUrl(account.apiBase() + QStringLiteral("/user/repos"));
        q.addQueryItem(QStringLiteral("sort"), QStringLiteral("updated"));
    } else {
        url = QUrl(account.apiBase() + QStringLiteral("/projects"));
        q.addQueryItem(QStringLiteral("membership"), QStringLiteral("true"));
        q.addQueryItem(QStringLiteral("simple"), QStringLiteral("true"));
        q.addQueryItem(QStringLiteral("order_by"), QStringLiteral("last_activity_at"));
    }
    q.addQueryItem(QStringLiteral("per_page"), QString::number(kPerPage));
    q.addQueryItem(QStringLiteral("page"), QString::number(page));
    url.setQuery(q);
    onJson(request(QStringLiteral("GET"), url.toString(), token), this,
           [this, account, token, page, acc, cb](const QJsonDocument &doc, const QString &err) mutable {
               if (!err.isEmpty()) {
                   cb(acc, err);
                   return;
               }
               const QJsonArray arr = doc.array();
               for (const QJsonValue &v : arr) {
                   const HostedRepo r = account.kind == Account::GitHub ? githubRepo(v.toObject()) : gitlabRepo(v.toObject());
                   if (trustedCloneUrl(account, r.cloneUrl))
                       acc.append(r);
               }
               if (arr.size() == kPerPage && page < kMaxPages)
                   listPage(account, token, page + 1, acc, cb);
               else
                   cb(acc, QString());
           });
}

void HostingApi::createRepo(const Account &account, const QString &name, const QString &description, bool isPrivate,
                            std::function<void(HostedRepo, QString)> cb)
{
    AccountStore::instance().token(account, [this, account, name, description, isPrivate, cb](const QString &token, const QString &err) {
        if (!err.isEmpty()) {
            cb({}, err);
            return;
        }
        QJsonObject body;
        body.insert(QStringLiteral("name"), name);
        body.insert(QStringLiteral("description"), description);
        QString path;
        if (account.kind == Account::GitHub) {
            body.insert(QStringLiteral("private"), isPrivate);
            path = QStringLiteral("/user/repos");
        } else {
            body.insert(QStringLiteral("visibility"), isPrivate ? QStringLiteral("private") : QStringLiteral("public"));
            path = QStringLiteral("/projects");
        }
        onJson(request(QStringLiteral("POST"), account.apiBase() + path, token, QJsonDocument(body).toJson(QJsonDocument::Compact)),
               this, [account, cb](const QJsonDocument &doc, const QString &e) {
                   if (!e.isEmpty()) {
                       cb({}, e);
                       return;
                   }
                   const HostedRepo r = account.kind == Account::GitHub ? githubRepo(doc.object()) : gitlabRepo(doc.object());
                   if (!trustedCloneUrl(account, r.cloneUrl))
                       cb({}, QCoreApplication::translate("HostingApi", "Unexpected clone URL from %1.").arg(account.host));
                   else
                       cb(r, QString());
               });
    });
}

// ───────────────────────────── web helpers ─────────────────────────────

namespace Hosting {

Account::Kind guessKind(const QString &host)
{
    if (const Account *a = AccountStore::instance().forHost(host))
        return a->kind;
    return host.contains(QLatin1String("gitlab"), Qt::CaseInsensitive) ? Account::GitLab : Account::GitHub;
}

QString repoWebUrl(const RemoteUrl &remote)
{
    QUrl u;
    u.setScheme(QStringLiteral("https"));
    u.setHost(remote.host);
    u.setPath(QLatin1Char('/') + remote.path);
    return u.toString();
}

QString newPullRequestUrl(const RemoteUrl &remote, const QString &branch)
{
    QUrl u(repoWebUrl(remote));
    if (guessKind(remote.host) == Account::GitLab) {
        u.setPath(u.path() + QStringLiteral("/-/merge_requests/new"));
        QUrlQuery q;
        q.addQueryItem(QStringLiteral("merge_request[source_branch]"), branch);
        u.setQuery(q);
    } else {
        u.setPath(u.path() + QStringLiteral("/compare/") + branch);
        u.setQuery(QStringLiteral("expand=1"));
    }
    return u.toString();
}

QString commitEmail(const Account &account, const QJsonObject &user)
{
    if (account.kind == Account::GitLab)
        return user.value(QStringLiteral("commit_email")).toString();
    const QString email = user.value(QStringLiteral("email")).toString(); // only filled in when it is public
    const qint64 id = user.value(QStringLiteral("id")).toInteger();
    if (!email.isEmpty() || id <= 0 || account.host != QLatin1String("github.com"))
        return email;
    return QStringLiteral("%1+%2@users.noreply.github.com").arg(id).arg(account.login);
}

QString tokenPageUrl(Account::Kind kind, const QString &host)
{
    if (kind == Account::GitHub)
        return QStringLiteral("https://%1/settings/tokens/new?scopes=repo,read:org,workflow&description=GitDesk%20Qt").arg(host);
    return QStringLiteral("https://%1/-/user_settings/personal_access_tokens?name=GitDesk%20Qt&scopes=api,read_user,write_repository")
        .arg(host);
}

bool isAskPassInvocation()
{
    return qEnvironmentVariable("GITDESK_ASKPASS") == QLatin1String("1");
}

static void writeOut(const QByteArray &data)
{
#ifdef Q_OS_WIN
    // GUI-subsystem process: write to the pipe git gave us directly.
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written = 0;
    if (h && h != INVALID_HANDLE_VALUE)
        WriteFile(h, data.constData(), DWORD(data.size()), &written, nullptr);
#else
    fwrite(data.constData(), 1, size_t(data.size()), stdout);
    fflush(stdout);
#endif
}

int runAskPass(int argc, char *argv[])
{
    // git calls: <askpass> "Username for 'https://host': " / "Password for 'https://user@host': "
    const QString prompt = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    static const QRegularExpression re(QStringLiteral("'([A-Za-z][A-Za-z0-9+.-]*)://(?:[^@'/]*@)?([^'/:]+)(?::\\d+)?[^']*'"));
    const auto m = re.match(prompt);
    if (!m.hasMatch() || m.captured(1).compare(QLatin1String("https"), Qt::CaseInsensitive) != 0)
        return 1; // only ever hand a token to https remotes
    const Account *account = AccountStore::instance().forHost(m.captured(2));
    if (!account || account->fromGit) // git's own helper has already been asked
        return 1;
    if (prompt.startsWith(QLatin1String("Username"))) {
        writeOut(account->gitUsername().toUtf8() + '\n');
        return 0;
    }
    if (!prompt.startsWith(QLatin1String("Password")))
        return 1;
    QString token, error;
    QEventLoop loop;
    AccountStore::instance().token(*account, [&](const QString &t, const QString &e) {
        token = t;
        error = e;
        loop.quit();
    });
    loop.exec();
    if (token.isEmpty()) {
        fprintf(stderr, "GitDesk Qt: %s\n", qPrintable(error));
        return 1;
    }
    writeOut(token.toUtf8() + '\n');
    return 0;
}

} // namespace Hosting
