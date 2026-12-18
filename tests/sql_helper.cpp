// Test helper only: renthub_test_sql <database-name|-> "<SQL>"
// Runs one statement on XAMPP with the same connection settings as RentHub and prints the first column.
#include "storage/RentHubDatabase.hpp"
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: renthub_test_sql <database-name|-> \"<SQL>\"\n";
        return 1;
    }
    try {
        const std::string name = argv[1];
        db::MySqlConnection connection(RentHubDatabase::settings(name == "-" ? "renthub" : name), name != "-");
        const auto result = connection.query(argv[2]);
        for (const auto& row : result.rows) std::cout << row.str(result.columns.front()) << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
