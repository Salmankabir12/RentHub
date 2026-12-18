#pragma once
#include "BusinessSubscriptions.hpp"
#include "RentalFulfillment.hpp"
#include <cctype>
#include <sstream>

inline const char* categoryName(EquipmentCategory category) {
    switch (category) {
        case EquipmentCategory::UNCATEGORIZED: return "Uncategorized";
        case EquipmentCategory::CAMERA: return "Cameras";
        case EquipmentCategory::PROJECTOR: return "Projectors";
        case EquipmentCategory::AUDIO_VIDEO: return "Audio and video";
        case EquipmentCategory::SPORTS: return "Sports equipment";
        case EquipmentCategory::BICYCLE: return "Bicycles";
        case EquipmentCategory::COMPUTER_ACCESSORIES: return "Storage and computer accessories";
    }
    return "";
}

enum class ConfirmationMode { PER_LISTING, MANUAL, INSTANT };

struct Branch {
    std::string owner, name, address;
};

struct Storefront {
    std::string description;
    ConfirmationMode mode = ConfirmationMode::PER_LISTING;
};

struct CatalogPeriod {
    RentalTime start, end;
    int quantity;
};

struct CatalogFilter {
    std::string keyword, business, location;
    std::optional<EquipmentCategory> category;
    std::optional<CatalogPeriod> period;
};

struct CatalogMatch {
    const EquipmentListing* listing;
    int available;
};

class EquipmentCatalog {
    EquipmentInventory& inventory;
    const BusinessSubscriptions& businesses;
    const RentalFulfillment& fulfillment;
    const BookingService& bookings;
    ActivityPublisher& events;
    std::map<int, Branch> branches;
    std::map<std::string, Storefront> profiles;

    static void requireOwner(const Account& owner) {
        if (owner.role() != Role::BUSINESS_OWNER || !AccountRegistry::instance().isRegistered(owner))
            throw std::invalid_argument("Sign in as the business owner");
    }

    static bool filled(const std::string& text, std::size_t limit) {
        return text.size() <= limit && text.find_first_not_of(" \r\n\t") != std::string::npos;
    }

    static std::string lower(std::string text) {
        std::ranges::transform(text, text.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return text;
    }

    static std::vector<std::string> searchWords(const std::string& text) {
        std::istringstream input(lower(text));
        std::vector<std::string> words;
        for (std::string word; input >> word;) words.push_back(std::move(word));
        return words;
    }

    bool hasOpenRental(int listing, RentalTime now) const {
        return std::ranges::any_of(bookings.all(), [&](const auto& entry) {
            const auto& booking = entry.second;
            return booking.listing == listing && ((bookings.holdsStock(booking) && booking.quote.ends > now) ||
                booking.status == BookingStatus::CHECKED_OUT || booking.status == BookingStatus::RETURNED);
        });
    }

    // Observer - Send catalog edits to the audit log with the acting business and change details.
    void publish(const Account& actor, Action action, std::string detail) {
        ActivityEvent event{0, action, "", actor.id(), actor.id()};
        event.detail = std::move(detail);
        events.publishEvent(std::move(event));
    }

public:
    EquipmentCatalog(EquipmentInventory& inventory, const BusinessSubscriptions& businesses,
            const RentalFulfillment& fulfillment, const BookingService& bookings, ActivityPublisher& events)
        : inventory(inventory), businesses(businesses), fulfillment(fulfillment), bookings(bookings), events(events) {}

    const auto& allBranches() const { return branches; }
    const auto& allProfiles() const { return profiles; }

    // Proxy - After permission checks, confirm the business can publish and take ownership from
    // the authenticated account. A newly created listing needs no separate admin decision.
    int addListing(const Account& owner, EquipmentListing listing) {
        businesses.requireListingAccess(owner);
        listing.owner = owner.id();
        return inventory.add(std::move(listing));
    }

    int saveBranch(const Account& owner, int id, std::string name, std::string address, RentalTime now) {
        requireOwner(owner);
        if (!filled(name, 100) || !filled(address, 240))
            throw std::invalid_argument("Enter the branch name and pickup address");
        if (!id) {
            id = branches.empty() ? 1 : branches.rbegin()->first + 1;
        } else {
            const auto existing = branches.find(id);
            if (existing == branches.end() || existing->second.owner != owner.id())
                throw std::invalid_argument("This branch belongs to another business or does not exist");
            if (existing->second.address != address && std::ranges::any_of(inventory.all(), [&](const auto& entry) {
                return entry.second.catalog.branch == id && hasOpenRental(entry.first, now);
            }))
                throw std::invalid_argument("Finish the branch's open rentals before changing its pickup address");
        }
        branches.insert_or_assign(id, Branch{owner.id(), std::move(name), std::move(address)});
        publish(owner, Action::BRANCH_UPDATED, "Branch " + std::to_string(id));
        return id;
    }

    void updateProfile(const Account& owner, Storefront profile) {
        requireOwner(owner);
        if (profile.description.size() > 400 || profile.mode < ConfirmationMode::PER_LISTING ||
            profile.mode > ConfirmationMode::INSTANT)
            throw std::invalid_argument("Enter a valid confirmation mode and a description of up to 400 characters");
        restoreProfile(owner.id(), std::move(profile));
        publish(owner, Action::STOREFRONT_UPDATED, "");
    }

    const Storefront* storefront(const std::string& owner) const {
        const auto it = profiles.find(owner);
        return it == profiles.end() ? nullptr : &it->second;
    }

    std::optional<bool> confirmationOverride(const std::string& owner) const {
        const auto* profile = storefront(owner);
        if (!profile || profile->mode == ConfirmationMode::PER_LISTING) return std::nullopt;
        return profile->mode == ConfirmationMode::INSTANT;
    }

    // The protection proxy authorizes the listing owner before this operation.
    void updateListing(const Account& owner, int id, CatalogDetails details, RentalTime now) {
        const auto& listing = inventory.get(id);
        if (details.category < EquipmentCategory::UNCATEGORIZED || details.category > EquipmentCategory::COMPUTER_ACCESSORIES ||
            details.description.size() > 400)
            throw std::invalid_argument("Enter a valid category and a description of up to 400 characters");
        requireBranch(listing.owner, details.branch);
        if (details.branch != listing.catalog.branch && hasOpenRental(id, now))
            throw std::invalid_argument("Finish this listing's open rentals before moving its pickup branch");
        inventory.updateCatalog(id, std::move(details));
        publish(owner, Action::LISTING_CATALOG_UPDATED, "Listing " + std::to_string(id));
    }

    void requireBranch(const std::string& owner, int id) const {
        if (!id) return;
        const auto it = branches.find(id);
        if (it == branches.end() || it->second.owner != owner)
            throw std::invalid_argument("Select a branch owned by this business");
    }

    std::string pickupLocation(const EquipmentListing& listing) const {
        if (listing.catalog.branch) {
            const auto& branch = branches.at(listing.catalog.branch);
            return branch.name + " | " + branch.address;
        }
        const auto* application = businesses.findApplication(listing.owner);
        return application ? application->address : "";
    }

    std::vector<CatalogMatch> search(const CatalogFilter& filter, RentalTime now) const {
        const auto words = searchWords(filter.keyword);
        const auto business = lower(filter.business);
        const auto location = lower(filter.location);
        std::vector<CatalogMatch> result;
        for (const auto& [id, listing] : inventory.all()) {
            const auto* application = businesses.findApplication(listing.owner);
            if (!businesses.visible(listing.owner)) continue;
            if (filter.category && *filter.category != listing.catalog.category) continue;
            if (!words.empty()) {
                const auto searchable = lower(listing.name + " " + listing.catalog.description + " " +
                    categoryName(listing.catalog.category) + " " + application->name);
                if (std::ranges::none_of(words, [&](const auto& word) {
                    return searchable.find(word) != std::string::npos;
                })) continue;
            }
            if (lower(application->name + " " + listing.owner).find(business) == std::string::npos ||
                lower(pickupLocation(listing)).find(location) == std::string::npos) continue;
            const auto start = filter.period ? filter.period->start : now;
            const auto end = filter.period ? filter.period->end : now + std::chrono::seconds{1};
            const int available = fulfillment.available(id, start, end);
            if (filter.period && available < filter.period->quantity) continue;
            result.push_back({&listing, available});
        }
        return result;
    }

    void restoreBranch(int id, Branch branch) {
        if (id < 1 || !branches.emplace(id, std::move(branch)).second)
            throw std::invalid_argument("Invalid saved branch");
    }

    void restoreProfile(std::string owner, Storefront profile) {
        profiles.insert_or_assign(std::move(owner), std::move(profile));
    }
};
