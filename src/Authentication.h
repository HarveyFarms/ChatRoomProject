
#ifndef AUTHENTICATION_H
#define AUTHENTICATION_H

#include "User.h"

#include <vector>
#include <string>
#include <functional>

class Authentication
{
private:
    std::vector<User*> users;

public:
    Authentication();
    ~Authentication();

    User* registerUser(
        const std::string& username,
        const std::string& email,
        const std::string& password,
        const std::function<void(
            const std::string&,
            const std::string&,
            UserRole
        )>& saveAccount
    );

    User* restoreUser(
        const std::string& id,
        const std::string& username,
        const std::string& email,
        const std::string& passwordHash,
        UserRole role
    );

    User* login(
        const std::string& username,
        const std::string& password
    );

    void logout(User* user);

    User* findUserByUsername(
        const std::string& username
    ) const;

    User* findUserByEmail(
        const std::string& email
    ) const;
};

#endif

