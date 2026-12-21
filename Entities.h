#pragma once
#include <string>
#include <vector>
#include <ctime>
#include <algorithm>

enum class MembershipType { GOLD_STAR, EXECUTIVE };
enum class OrderStatus { PENDING_PAYMENT, PAID, PREPARING, SHIPPED, COMPLETED, CANCELLED };

class Member {
private:
    std::string memberId;
    std::string cardNumber;
    std::string name;
    std::string email;
    MembershipType membershipType;
    std::string expiryDate; // 格式 "YYYY-MM-DD"
    double rewardBalance;

public:
    Member(std::string id, std::string card, std::string n, std::string e,
        MembershipType type, std::string exp, double balance)
        : memberId(id), cardNumber(card), name(n), email(e),
        membershipType(type), expiryDate(exp), rewardBalance(balance) {
    }

    bool isMembershipValid(const std::string& currentDate) const {
        return expiryDate >= currentDate; // BR-01
    }

    double getCashbackRate() const {
        return (membershipType == MembershipType::EXECUTIVE) ? 0.02 : 0.0; // BR-02
    }

    bool deductReward(double amount) {
        if (amount < 0 || amount > rewardBalance) return false;
        rewardBalance -= amount;
        return true;
    }

    void addReward(double amount) {
        if (amount > 0) rewardBalance += amount;
    }

    std::string getId() const { return memberId; }
    double getRewardBalance() const { return rewardBalance; }
};

class BulkProduct {
private:
    std::string itemNumber;
    std::string name;
    std::string category;
    double unitPrice;
    int bulkThreshold;
    double bulkDiscountPerUnit;
    int maxLimitPerOrder;
    int stockQty;
    int reservedQty;
    bool isActive;

public:
    BulkProduct(std::string itemNo, std::string n, std::string cat, double price,
        int threshold, double discPerUnit, int maxLimit, int stock, int reserved, bool active)
        : itemNumber(itemNo), name(n), category(cat), unitPrice(price),
        bulkThreshold(threshold), bulkDiscountPerUnit(discPerUnit),
        maxLimitPerOrder(maxLimit), stockQty(stock), reservedQty(reserved), isActive(active) {
    }

    int getAvailableStock() const {
        return stockQty - reservedQty;
    }

    bool checkPurchaseLimit(int currentQty, int addQty) const {
        return (addQty > 0) && ((currentQty + addQty) <= maxLimitPerOrder); // BR-04
    }

    double calculateUnitFinalPrice(int totalQty) const {
        if (totalQty >= bulkThreshold) {
            return unitPrice - bulkDiscountPerUnit; // BR-03
        }
        return unitPrice;
    }

    bool reserveStock(int qty) {
        if (qty <= 0 || qty > getAvailableStock()) return false;
        reservedQty += qty; // BR-06
        return true;
    }

    void releaseStock(int qty) {
        reservedQty = std::max(0, reservedQty - qty); // BR-06
    }

    void commitStock(int qty) {
        stockQty = std::max(0, stockQty - qty);
        reservedQty = std::max(0, reservedQty - qty); // BR-06 出貨正式扣庫存
    }

    int getStockQty() const { return stockQty; }
    int getReservedQty() const { return reservedQty; }
    std::string getItemNumber() const { return itemNumber; }
    std::string getName() const { return name; }
    double getUnitPrice() const { return unitPrice; }
    int getBulkThreshold() const { return bulkThreshold; }
    double getBulkDiscountPerUnit() const { return bulkDiscountPerUnit; }
};

struct Coupon {
    std::string couponCode;
    double minSpend;
    double discountAmount;
    bool isActive;
    std::string expiryDate;

    bool isApplicable(double subtotal, const std::string& currentDate) const {
        return isActive && (expiryDate >= currentDate) && (subtotal >= minSpend);
    }
};

struct CartItem {
    std::string itemNumber;
    int quantity;
};

class Cart {
private:
    std::string cartId;
    std::string memberId;
    std::vector<CartItem> items;

public:
    void bindMember(const std::string& mId) { memberId = mId; }
    const std::vector<CartItem>& getItems() const { return items; }
    void clear() { items.clear(); }

    bool addItem(const BulkProduct& prod, int addQty) {
        int currentQty = 0;
        for (auto& item : items) {
            if (item.itemNumber == prod.getItemNumber()) {
                currentQty = item.quantity;
                if (!prod.checkPurchaseLimit(currentQty, addQty)) return false;
                if ((currentQty + addQty) > prod.getAvailableStock()) return false;
                item.quantity += addQty;
                return true;
            }
        }
        if (!prod.checkPurchaseLimit(0, addQty)) return false;
        if (addQty > prod.getAvailableStock()) return false;
        items.push_back({ prod.getItemNumber(), addQty });
        return true;
    }
};

struct OrderItem {
    std::string itemNumber;
    double originalUnitPrice; // 原始單價快照
    int quantity;

    double getItemSubtotal() const {
        return originalUnitPrice * quantity;
    }
};

class Order {
public:
    std::string orderId;
    std::string memberId;
    OrderStatus status = OrderStatus::PENDING_PAYMENT;
    double subtotal = 0.0;
    double bulkDiscount = 0.0;
    double couponDiscount = 0.0;
    double rewardUsed = 0.0;
    double finalAmount = 0.0;
    double earnedReward = 0.0;
    bool rewardIssued = false; // BR-09 防重複發放
    std::vector<OrderItem> items;

    bool isRewardIssued() const { return rewardIssued; }

    void markRewardIssued(double amount) {
        earnedReward = amount;
        rewardIssued = true;
    }
};