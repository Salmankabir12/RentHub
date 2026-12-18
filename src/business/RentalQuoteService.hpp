#pragma once
#include "RentalWindow.hpp"
#include <memory>
#include <vector>
#include <string>
// A listing offers named extras. Only the customer's selected extras enter calculate().
struct OptionalService {std::string name; Money price;};
// Decorator - Both the original charge and each optional service expose the same total() method.
// The virtual destructor lets a unique_ptr<RentalCharge> clean up either implementation.
class RentalCharge {public: virtual ~RentalCharge()=default; virtual Money total() const=0;};
// BaseCharge is the innermost object. Its total() returns the rental price before extras.
class BaseCharge final: public RentalCharge {Money amount; public: explicit BaseCharge(Money a):amount(a){} Money total() const override{return amount;}};
// WithOptionalService owns the previous charge. Its total() asks that charge for its total,
// then adds this service's fee. Two wrappers around 500 with fees 40 and 10 return 550.
class WithOptionalService final: public RentalCharge {std::unique_ptr<RentalCharge> rental; Money fee; public: WithOptionalService(std::unique_ptr<RentalCharge> r,Money f):rental(std::move(r)),fee(f){} Money total() const override{return rental->total()+fee;}};
// Quote stores the results after the temporary chain of charge objects has been destroyed.
struct Quote {
    Money base, rental, deposit;
    RentalTime pickup, ends;
    // Keep the chosen billing unit and price for extensions even if the listing's rates change.
    int hoursPerPeriod = 0;
    Money acceptedRate = 0;
    Money lateFeePerHour = 0;

    // rental already includes selected extras. Add the deposit once when showing the final total.
    Money total() const { return rental + deposit; }
};

class RentalQuoteService {
public:
    // Strategy chooses the price and duration. Decorator adds services to that price.
    // All monetary inputs are in paisa. Reject invalid counts and prices before using them.
    Quote calculate(const RentalWindow& window, Money hourly, Money daily, Money deposit,
            const std::vector<OptionalService>& services) const {
        window.validate();
        if (hourly < 0 || daily < 0 || deposit < 0 || hourly > 100000000 || daily > 100000000 || deposit > 100000000)
            throw std::invalid_argument("Invalid price");
        // Use the same Billing object that calculates the end time. The rate is per period per unit.
        const Money rate = window.billing.rate(hourly, daily);
        const Money base = rate * window.periods * window.quantity;
        // Start with the base price alone. With no optional services this object is the entire charge.
        std::unique_ptr<RentalCharge> charge = std::make_unique<BaseCharge>(base);
        for (const auto& service : services) {
            if (service.price < 0 || service.price > 100000000)
                throw std::invalid_argument("Invalid service price");
            // Move ownership of the previous charge into a new outer layer. Each selected fee applies once.
            charge = std::make_unique<WithOptionalService>(std::move(charge), service.price);
        }
        // Calling total() walks the layers. The deposit scales with quantity and stays outside the layers.
        // hours(1) saves 1 or 24 so a later extension can reconstruct the original strategy.
        return {base, charge->total(), deposit * window.quantity, window.pickup, window.end(),
            window.billing.hours(1), rate};
    }
};
