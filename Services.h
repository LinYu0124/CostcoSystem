#pragma once
#include "Entities.h"
#include <unordered_map>
#include <stdexcept>

// 外部金流介面
class IPaymentGateway {
public:
    virtual ~IPaymentGateway() = default;
    virtual bool authorizePayment(const Order& order) = 0;
};

class PricingService {
public:
    // BR-05 折抵順序：多箱優惠 -> 優惠券 -> 回饋金
    void calculateOrderPricing(
        Order& order,
        const Member& member,
        const Cart& cart,
        const std::unordered_map<std::string, BulkProduct*>& productMap,
        const Coupon* coupon,
        double requestedReward,
        const std::string& currentDate
    ) {
        order.subtotal = 0.0;
        order.bulkDiscount = 0.0;
        order.items.clear();

        for (const auto& ci : cart.getItems()) {
            auto it = productMap.find(ci.itemNumber);
            if (it == productMap.end()) continue;
            BulkProduct* p = it->second;

            order.items.push_back({ ci.itemNumber, p->getUnitPrice(), ci.quantity });
            order.subtotal += p->getUnitPrice() * ci.quantity;

            if (ci.quantity >= p->getBulkThreshold()) {
                order.bulkDiscount += p->getBulkDiscountPerUnit() * ci.quantity;
            }
        }

        double afterBulk = order.subtotal - order.bulkDiscount;
        order.couponDiscount = (coupon && coupon->isApplicable(afterBulk, currentDate))
            ? coupon->discountAmount : 0.0;

        double afterCoupon = std::max(0.0, afterBulk - order.couponDiscount);
        // 回饋金折抵不可超過餘額與剩餘應付金額
        order.rewardUsed = std::min({ requestedReward, member.getRewardBalance(), afterCoupon });
        order.finalAmount = afterCoupon - order.rewardUsed;
        order.earnedReward = order.finalAmount * member.getCashbackRate();
    }
};

class InventoryService {
public:
    // 預扣整單庫存；任一商品失敗則回補本次已成功預扣的品項 (NFR-01)
    bool reserveForOrder(Order& order, std::unordered_map<std::string, BulkProduct*>& productMap) {
        std::vector<std::pair<BulkProduct*, int>> reservedList;

        for (const auto& item : order.items) {
            auto it = productMap.find(item.itemNumber);
            if (it == productMap.end() || !it->second->reserveStock(item.quantity)) {
                // 部分失敗 -> 立即回補已預扣品項
                for (auto& r : reservedList) {
                    r.first->releaseStock(r.second);
                }
                return false;
            }
            reservedList.push_back({ it->second, item.quantity });
        }
        return true;
    }

    void releaseForOrder(const Order& order, std::unordered_map<std::string, BulkProduct*>& productMap) {
        for (const auto& item : order.items) {
            auto it = productMap.find(item.itemNumber);
            if (it != productMap.end()) it->second->releaseStock(item.quantity);
        }
    }

    void commitForOrder(const Order& order, std::unordered_map<std::string, BulkProduct*>& productMap) {
        for (const auto& item : order.items) {
            auto it = productMap.find(item.itemNumber);
            if (it != productMap.end()) it->second->commitStock(item.quantity);
        }
    }
};

class OrderService {
private:
    PricingService pricingService;
    InventoryService inventoryService;
    IPaymentGateway* paymentGateway;

public:
    OrderService(IPaymentGateway* pg) : paymentGateway(pg) {}

    // 結帳流程（對齊圖 4-2）
    Order checkout(
        Member& member,
        Cart& cart,
        std::unordered_map<std::string, BulkProduct*>& productMap,
        const Coupon* coupon,
        double requestedReward,
        const std::string& currentDate,
        const std::string& newOrderId
    ) {
        if (!member.isMembershipValid(currentDate)) {
            throw std::runtime_error("會員卡已過期，請先續約 (BR-01)");
        }

        Order order;
        order.orderId = newOrderId;
        order.memberId = member.getId();

        // 1. 計價與計算折抵
        pricingService.calculateOrderPricing(order, member, cart, productMap, coupon, requestedReward, currentDate);

        // 2. 扣除回饋金
        if (!member.deductReward(order.rewardUsed)) {
            throw std::runtime_error("回饋金餘額不足");
        }

        // 3. 預扣庫存（失敗則回補回饋金）
        if (!inventoryService.reserveForOrder(order, productMap)) {
            member.addReward(order.rewardUsed);
            order.status = OrderStatus::CANCELLED;
            throw std::runtime_error("庫存不足，已中止結帳並回補回饋金");
        }

        // 4. 外部金流授權（失敗或逾時則釋放庫存並回補回饋金）
        if (paymentGateway->authorizePayment(order)) {
            order.status = OrderStatus::PAID;
            cart.clear();
            return order;
        }
        else {
            inventoryService.releaseForOrder(order, productMap);
            member.addReward(order.rewardUsed);
            order.status = OrderStatus::CANCELLED;
            throw std::runtime_error("金流授權失敗，已取消訂單並回補庫存與回饋金");
        }
    }

    // 確認收貨與黑鑽 2% 回饋金入帳（對齊圖 4-3, BR-02, BR-09）
    bool completeOrder(Order& order, Member& member) {
        if (order.status != OrderStatus::SHIPPED) return false;
        order.status = OrderStatus::COMPLETED;

        if (!order.isRewardIssued() && member.getCashbackRate() > 0.0) {
            double reward = order.finalAmount * member.getCashbackRate();
            member.addReward(reward);
            order.markRewardIssued(reward);
        }
        return true;
    }

    // 取消訂單（對齊 BR-06, BR-07, BR-08）
    bool cancelOrder(Order& order, Member& member, std::unordered_map<std::string, BulkProduct*>& productMap) {
        if (order.status == OrderStatus::SHIPPED ||
            order.status == OrderStatus::COMPLETED ||
            order.status == OrderStatus::CANCELLED) {
            return false;
        }
        inventoryService.releaseForOrder(order, productMap);
        member.addReward(order.rewardUsed);
        order.status = OrderStatus::CANCELLED;
        return true;
    }
};
    // 對應圖 4-1 階段二與類別圖：訪客驗證服務 (GuestAuthService)
    class GuestAuthService {
    private:
        Member* currentMember = nullptr;

    public:
        Member* getCurrentMember() const {
            return currentMember;
        }

        Member* login(Member* member, const std::string& email, const std::string& password) {
            if (!member || email.empty() || password.empty()) {
                return nullptr;
            }
            currentMember = member;
            return currentMember;
        }

        void logout() {
            currentMember = nullptr;
        }

        void bindGuestCart(Cart& cart, const std::string& memberId) {
            cart.bindMember(memberId);
        }
    };