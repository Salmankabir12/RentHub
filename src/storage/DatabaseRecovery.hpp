#pragma once
#include "RentHubDatabase.hpp"
#include "RentHubState.hpp"

// Backup and restore between XAMPP databases: the source is read and fully validated by
// RentHubState, copied into a brand-new database, then read back and compared before it is kept.
class DatabaseRecovery {
public:
    static void copy(const std::string& source, const std::string& destination) {
        RentHubDatabase::settings(source);
        RentHubDatabase::settings(destination);
        if (source == destination) throw std::invalid_argument("Choose a different destination database name");
        if (!RentHubDatabase::exists(source))
            throw std::invalid_argument("Source must be an existing RentHub database");

        RentHubState state;
        state.restore(RentHubDatabase(source, false).snapshot());
        const auto expected = state.snapshot();

        // CREATE DATABASE without IF NOT EXISTS fails if the name is already taken.
        try {
            RentHubDatabase::createNew(destination);
        } catch (const db::DbError& error) {
            if (error.code == 1007)
                throw std::invalid_argument("The destination already exists. Choose a new database name");
            throw;
        }
        try {
            RentHubDatabase(destination).save(state);
            RentHubState check;
            check.restore(RentHubDatabase(destination, false).snapshot());
            if (check.snapshot() != expected) throw std::runtime_error("The copied database did not match the source");
        } catch (...) {
            try { RentHubDatabase::drop(destination); } catch (...) {}
            throw;
        }
    }
};
