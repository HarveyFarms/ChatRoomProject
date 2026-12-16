#include "Authentication.h"
#include "PasswordHasher.h"

#include <iostream>
#include <QUuid>

Authentication::Authentication()
{}

Authentication::~Authentication()
{
    for (User* user : users)
    {
        delete user;
    }

    users.clear();
}

User* Authentication::registerUser(
    const std::string& username,
    const std::string& email,
    const std::string& password,
    const std::function<void(
        const std::string&,
        const std::string&,
        UserRole
    )>& saveAccount)
{
    if (findUserByUsername(username) != nullptr)
    {
        std::cout << "Username already exists.\n";
        return nullptr;
    }

    if (findUserByEmail(email) != nullptr)
    {
        std::cout << "Email already registered.\n";
        return nullptr;
    }

    std::string passwordHash =
        PasswordHasher::hashPassword(password);

    std::string userId =
        QUuid::createUuid()
        .toString(QUuid::WithoutBraces)
        .toStdString();

    UserRole role = users.empty()
        ? UserRole::OWNER
        : UserRole::MEMBER;

    // Save the account before adding it to memory.
    if (saveAccount)
    {
        saveAccount(userId, passwordHash, role);
    }

    User* newUser = new User(
        userId,
        username,
        email,
        passwordHash
    );

    newUser->setRole(role);

    users.push_back(newUser);

    return newUser;
}

User* Authentication::restoreUser(
    const std::string& id,
    const std::string& username,
    const std::string& email,
    const std::string& passwordHash,
    UserRole role)
{
    User* newUser = new User(
        id,
        username,
        email,
        passwordHash
    );

    newUser->setRole(role);

    users.push_back(newUser);

    return newUser;
}

User* Authentication::login(
    const std::string& username,
    const std::string& password)
{
    User* user = findUserByUsername(username);

    if (user == nullptr)
    {
        return nullptr;
    }

    if (user->isBanned())
    {
        return nullptr;
    }

    if (!user->verifyPassword(password))
    {
        return nullptr;
    }

    user->setOnline();

    std::cout << "Login successful. Welcome, "
        << user->getUsername()
        << "!\n";

    return user;
}

void Authentication::logout(User* user)
{
    if (user == nullptr)
    {
        return;
    }

    user->setOffline();

    std::cout << user->getUsername()
        << " has logged out.\n";
}

User* Authentication::findUserByUsername(
    const std::string& username) const
{
    for (User* user : users)
    {
        if (user->getUsername() == username)
        {
            return user;
        }
    }

    return nullptr;
}

User* Authentication::findUserByEmail(
    const std::string& email) const
{
    for (User* user : users)
    {
        if (user->getEmail() == email)
        {
            return user;
        }
    }

    return nullptr;
}
