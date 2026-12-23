#include "hosting/Hosting.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QUrl>
#include <QUrlQuery>

#if __has_include(<qt6keychain/keychain.h>)
#  include <qt6keychain/keychain.h>
#else
#  include <keychain.h> // built from source (FetchContent)
#endif

#include <algorithm>
#include <cstdio>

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

QStringList AccountStore::hosts() const
{
    QStringList h;
    for (const Account &a : m_accounts)
        if (!h.contains(a.host, Qt::CaseInsensitive))
            h << a.host;
    return h;
}

void AccountStore::add(const Account &account, const QString &token, std::function<void(QString)> cb)
{
    auto *job = new QKeychain::WritePasswordJob(kKeychainService);
    job->setAutoDelete(true);
    job->setKey(keychainKey(account));
    job->setTextData(token);
    connect(job, &QKeychain::Job::finished, this, [this, account, cb](QKeychain::Job *j) {
        if (j->error() != QKeychain::NoError) {
            cb(tr("Could not save the token in the system credential store: %1").arg(j->errorString()));
            return;
        }
        // One account per host: git can only be given one identity for it.
        for (qsizetype i = m_accounts.size() - 1; i >= 0; --i)
            if (m_accounts[i].host.compare(account.host, Qt::CaseInsensitive) == 0 && m_accounts[i].id() != account.id())
                remove(m_accounts[i]);
        bool replaced = false;
        for (Account &a : m_accounts)
            if (a.id() == account.id()) {
                a = account;
                replaced = true;
            }
        if (!replaced)
            m_accounts.append(account);
        save();
        emit changed();
        cb(QString());
    });
    job->start();
}

void AccountStore::remove(const Account &account)
{
    auto *job = new QKeychain::DeletePasswordJob(kKeychainService);
    job->setAutoDelete(true);
    job->setKey(keychainKey(account));
    job->start();
    const QString id = account.id();
    m_accounts.erase(std::remove_if(m_accounts.begin(), m_accounts.end(), [&](const Account &a) { return a.id() == id; }),
                     m_accounts.end());
    save();
    emit changed();
}

void AccountStore::token(const Account &account, std::function<void(QString, QString)> cb) const
{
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
    if (!account)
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
