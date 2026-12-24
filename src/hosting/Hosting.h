#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QJsonObject;

// A GitHub / GitLab account. Its token is either a personal access token typed into the app (kept in the
// OS credential store through QtKeychain) or the sign-in git has already saved (fromGit). The latter is
// asked from git's credential helper every time and never copied: OAuth tokens expire and the helper
// renews them. Only metadata lives in the app settings.
struct Account
{
    enum Kind { GitHub, GitLab };
    Kind kind = GitHub;
    QString host;  // github.com, gitlab.com, git.example.com
    QString login;
    QString name;
    bool fromGit = false; // the token comes from git's credential helper
    QString gitUser;      // user name the helper knows the sign-in by (may differ from login)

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
    // Hosts whose token the app itself keeps; git's own helper serves the other ones.
    QStringList tokenHosts() const;

    // Connects with the sign-in git has saved for the host, without asking anything. cb(error).
    void addFromGit(Account::Kind kind, const QString &host, std::function<void(QString)> cb);
    // Does so for github.com, gitlab.com and the GitHub / GitLab servers of the listed repositories, except
    // hosts that are connected already or were removed by the user. cb(problems): saved but unusable sign-ins.
    void discover(std::function<void(QString)> cb);

    // Saves the account and its token. cb(error) — empty error on success.
    void add(const Account &account, const QString &token, std::function<void(QString)> cb);
    void remove(const Account &account);
    // Reads the token from the credential store or from git. cb(token, error).
    void token(const Account &account, std::function<void(QString, QString)> cb) const;

signals:
    void changed();

private:
    AccountStore();
    void load();
    void save() const;
    QStringList discoverableHosts() const;
    // Finds and checks git's sign-in. cb(account, found, error)
    void checkGitSignIn(Account::Kind kind, const QString &host, std::function<void(Account, bool, QString)> cb);

    QList<Account> m_accounts;
    QList<std::function<void(QString)>> m_discoverCallbacks; // not empty while discover() is running
};

// Minimal async REST client for the operations the app needs.
class HostingApi : public QObject
{
    Q_OBJECT
public:
    static HostingApi &instance();
    void setNetwork(QNetworkAccessManager *net) { m_net = net; } // for tests: a local fake server

    // Checks a token and returns the account it belongs to.
    void verify(Account::Kind kind, const QString &host, const QString &token,
                std::function<void(Account, QString)> cb);
    // Name and email the server knows the user by, for use in commits. Either may be empty.
    void commitIdentity(const Account &account, std::function<void(QString name, QString email)> cb);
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
// The email for commits from the server's answer to "who am I": only an address that is public or meant for commits.
QString commitEmail(const Account &account, const QJsonObject &user);
QString tokenPageUrl(Account::Kind kind, const QString &host);

// Entry point when git runs this executable as GIT_ASKPASS. Returns the process exit code.
int runAskPass(int argc, char *argv[]);
bool isAskPassInvocation();
} // namespace Hosting
