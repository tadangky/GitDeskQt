#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

// A GitHub / GitLab account signed in with a personal access token.
// Metadata lives in the app settings; the token itself only in the OS credential store (QtKeychain).
struct Account
{
    enum Kind { GitHub, GitLab };
    Kind kind = GitHub;
    QString host;  // github.com, gitlab.com, git.example.com
    QString login;
    QString name;

    QString id() const;           // keychain key
    QString kindName() const;     // "GitHub" / "GitLab"
    QString apiBase() const;      // REST API root
    QString webBase() const;      // https://host
    QString gitUsername() const;  // user name sent to git together with the token
    QString displayName() const;  // "login @ host"
};

struct HostedRepo
{
    QString fullName; // owner/name
    QString cloneUrl; // https URL
    QString webUrl;
    QString description;
    bool isPrivate = false;
};

// Parsed git remote URL (https, ssh://, or scp-like git@host:owner/repo).
struct RemoteUrl
{
    QString host;
    QString path; // owner/repo (may contain subgroups on GitLab), without .git
    bool valid() const { return !host.isEmpty() && path.contains(QLatin1Char('/')); }
    static RemoteUrl parse(const QString &url);
};

class AccountStore : public QObject
{
    Q_OBJECT
public:
    static AccountStore &instance();

    QList<Account> accounts() const { return m_accounts; }
    const Account *forHost(const QString &host) const;
    QStringList hosts() const;

    // Saves the account and its token. cb(error) — empty error on success.
    void add(const Account &account, const QString &token, std::function<void(QString)> cb);
    void remove(const Account &account);
    // Reads the token from the credential store. cb(token, error).
    void token(const Account &account, std::function<void(QString, QString)> cb) const;

signals:
    void changed();

private:
    AccountStore();
    void load();
    void save() const;

    QList<Account> m_accounts;
};

// Minimal async REST client for the operations the app needs.
class HostingApi : public QObject
{
    Q_OBJECT
public:
    static HostingApi &instance();

    // Checks a token and returns the account it belongs to.
    void verify(Account::Kind kind, const QString &host, const QString &token,
                std::function<void(Account, QString)> cb);
    void listRepos(const Account &account, std::function<void(QList<HostedRepo>, QString)> cb);
    void createRepo(const Account &account, const QString &name, const QString &description, bool isPrivate,
                    std::function<void(HostedRepo, QString)> cb);

private:
    HostingApi();
    void listPage(const Account &account, const QString &token, int page, QList<HostedRepo> acc,
                  std::function<void(QList<HostedRepo>, QString)> cb);
    QNetworkReply *request(const QString &method, const QString &url, const QString &token, const QByteArray &body = {});

    QNetworkAccessManager *m_net;
};

// Web page helpers for a remote on a known host type.
namespace Hosting {
Account::Kind guessKind(const QString &host);
QString repoWebUrl(const RemoteUrl &remote);
QString newPullRequestUrl(const RemoteUrl &remote, const QString &branch);
QString tokenPageUrl(Account::Kind kind, const QString &host);

// Entry point when git runs this executable as GIT_ASKPASS. Returns the process exit code.
int runAskPass(int argc, char *argv[]);
bool isAskPassInvocation();
} // namespace Hosting
