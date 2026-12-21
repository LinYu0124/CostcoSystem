#pragma once
#include <mysql/jdbc.h>
#include <memory>
#include <string>
#include <vector>
#include <unordered_map>
#include <iostream>
#include "Entities.h"

class DatabaseManager {
private:
    std::string uri = "tcp://127.0.0.1:3306";
    std::string user = "root";
    std::string pass = "root";
    std::string dbName = "costco_db";
    std::unique_ptr<sql::Connection> con;

public:
    // 建立連線並強制設定 UTF-8（避免中文亂碼）
    bool connect() {
        try {
            sql::Driver* driver = get_driver_instance();
            con.reset(driver->connect(uri, user, pass));
            std::unique_ptr<sql::Statement> stmt(con->createStatement());
            stmt->execute("SET NAMES utf8mb4");
            stmt->execute("USE `" + dbName + "`");
            return true;
        }
        catch (sql::SQLException& e) {
            std::cerr << "[DB 錯誤] 連線失敗: " << e.what() << "\n";
            return false;
        }
    }

    // 1. 讀取單一會員資料 (對應 members 表)
    std::unique_ptr<Member> loadMember(const std::string& memberId) {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement("SELECT * FROM members WHERE member_id = ?")
        );
        pstmt->setString(1, memberId);
        std::unique_ptr<sql::ResultSet> res(pstmt->executeQuery());

        if (res->next()) {
            std::string typeStr = res->getString("membership_type");
            MembershipType type = (typeStr == "EXECUTIVE") ? MembershipType::EXECUTIVE : MembershipType::GOLD_STAR;
            return std::make_unique<Member>(
                res->getString("member_id"),
                res->getString("card_number"),
                res->getString("name"),
                res->getString("email"),
                type,
                res->getString("expiry_date"),
                res->getDouble("reward_balance")
            );
        }
        return nullptr;
    }

    // 2. 讀取所有上架量販商品 (對應 bulk_products 表)
    std::vector<std::unique_ptr<BulkProduct>> loadAllProducts() {
        std::vector<std::unique_ptr<BulkProduct>> list;
        std::unique_ptr<sql::Statement> stmt(con->createStatement());
        std::unique_ptr<sql::ResultSet> res(
            stmt->executeQuery("SELECT * FROM bulk_products WHERE is_active = 1")
        );

        while (res->next()) {
            list.push_back(std::make_unique<BulkProduct>(
                res->getString("item_number"),
                res->getString("name"),
                res->getString("category"),
                res->getDouble("unit_price"),
                res->getInt("bulk_threshold"),
                res->getDouble("bulk_discount_per_unit"),
                res->getInt("max_limit_per_order"),
                res->getInt("stock_qty"),
                res->getInt("reserved_qty"),
                res->getBoolean("is_active")
            ));
        }
        return list;
    }

    // 3. 結帳後將訂單與明細寫入 MySQL (對應 orders 與 order_items 表)
    void saveOrder(const Order& ord) {
        std::string statusStr = "PAID";
        if (ord.status == OrderStatus::PENDING_PAYMENT) statusStr = "PENDING_PAYMENT";
        else if (ord.status == OrderStatus::PREPARING) statusStr = "PREPARING";
        else if (ord.status == OrderStatus::SHIPPED) statusStr = "SHIPPED";
        else if (ord.status == OrderStatus::COMPLETED) statusStr = "COMPLETED";
        else if (ord.status == OrderStatus::CANCELLED) statusStr = "CANCELLED";

        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(
                "INSERT INTO orders (order_id, member_id, status, subtotal, bulk_discount, "
                "coupon_discount, reward_used, final_amount, earned_reward, reward_issued, paid_at) "
                "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, NOW())"
            )
        );
        pstmt->setString(1, ord.orderId);
        pstmt->setString(2, ord.memberId);
        pstmt->setString(3, statusStr);
        pstmt->setDouble(4, ord.subtotal);
        pstmt->setDouble(5, ord.bulkDiscount);
        pstmt->setDouble(6, ord.couponDiscount);
        pstmt->setDouble(7, ord.rewardUsed);
        pstmt->setDouble(8, ord.finalAmount);
        pstmt->setDouble(9, ord.earnedReward);
        pstmt->setBoolean(10, ord.rewardIssued);
        pstmt->executeUpdate();

        // 寫入訂單明細（含 original_unit_price 快照）
        int idx = 1;
        for (const auto& item : ord.items) {
            std::unique_ptr<sql::PreparedStatement> ipstmt(
                con->prepareStatement(
                    "INSERT INTO order_items (order_item_id, order_id, item_number, original_unit_price, quantity) "
                    "VALUES (?, ?, ?, ?, ?)"
                )
            );
            ipstmt->setString(1, ord.orderId + "-" + std::to_string(idx++));
            ipstmt->setString(2, ord.orderId);
            ipstmt->setString(3, item.itemNumber);
            ipstmt->setDouble(4, item.originalUnitPrice);
            ipstmt->setInt(5, item.quantity);
            ipstmt->executeUpdate();
        }
    }

    // 4. 更新會員回饋金餘額
    void updateMemberReward(const std::string& memberId, double newBalance) {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement("UPDATE members SET reward_balance = ? WHERE member_id = ?")
        );
        pstmt->setDouble(1, newBalance);
        pstmt->setString(2, memberId);
        pstmt->executeUpdate();
    }
    // 5. 更新商品庫存與預扣量（對應預扣 reserve、釋放 release、出貨正式扣庫存 commit）
    void updateProductStock(const std::string& itemNumber, int stockQty, int reservedQty) {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(
                "UPDATE bulk_products SET stock_qty = ?, reserved_qty = ? WHERE item_number = ?"
            )
        );
        pstmt->setInt(1, stockQty);
        pstmt->setInt(2, reservedQty);
        pstmt->setString(3, itemNumber);
        pstmt->executeUpdate();
    }

    // 6. 更新訂單狀態與時間戳記（出貨 / 確認收貨 / 取消）
    void updateOrderStatus(const Order& ord) {
        std::string statusStr = "PAID";
        std::string extraTimeSql = "";

        if (ord.status == OrderStatus::PENDING_PAYMENT) statusStr = "PENDING_PAYMENT";
        else if (ord.status == OrderStatus::PREPARING) statusStr = "PREPARING";
        else if (ord.status == OrderStatus::SHIPPED) {
            statusStr = "SHIPPED";
            extraTimeSql = ", shipped_at = NOW()";
        }
        else if (ord.status == OrderStatus::COMPLETED) {
            statusStr = "COMPLETED";
            extraTimeSql = ", completed_at = NOW()";
        }
        else if (ord.status == OrderStatus::CANCELLED) {
            statusStr = "CANCELLED";
        }

        std::string sql =
            "UPDATE orders SET status = ?, earned_reward = ?, reward_issued = ?" +
            extraTimeSql + " WHERE order_id = ?";

        std::unique_ptr<sql::PreparedStatement> pstmt(con->prepareStatement(sql));
        pstmt->setString(1, statusStr);
        pstmt->setDouble(2, ord.earnedReward);
        pstmt->setBoolean(3, ord.rewardIssued);
        pstmt->setString(4, ord.orderId);
        pstmt->executeUpdate();
    }

    // 7. 依會員編號查詢歷史訂單（供 OrderHistoryForm 使用）
    std::vector<Order> loadOrdersByMember(const std::string& memberId) {
        std::vector<Order> list;
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement("SELECT * FROM orders WHERE member_id = ? ORDER BY created_at DESC")
        );
        pstmt->setString(1, memberId);
        std::unique_ptr<sql::ResultSet> res(pstmt->executeQuery());

        while (res->next()) {
            Order ord;
            ord.orderId = res->getString("order_id");
            ord.memberId = res->getString("member_id");
            ord.subtotal = res->getDouble("subtotal");
            ord.bulkDiscount = res->getDouble("bulk_discount");
            ord.couponDiscount = res->getDouble("coupon_discount");
            ord.rewardUsed = res->getDouble("reward_used");
            ord.finalAmount = res->getDouble("final_amount");
            ord.earnedReward = res->getDouble("earned_reward");
            ord.rewardIssued = res->getBoolean("reward_issued");

            std::string s = res->getString("status");
            if (s == "PENDING_PAYMENT") ord.status = OrderStatus::PENDING_PAYMENT;
            else if (s == "PAID") ord.status = OrderStatus::PAID;
            else if (s == "PREPARING") ord.status = OrderStatus::PREPARING;
            else if (s == "SHIPPED") ord.status = OrderStatus::SHIPPED;
            else if (s == "COMPLETED") ord.status = OrderStatus::COMPLETED;
            else if (s == "CANCELLED") ord.status = OrderStatus::CANCELLED;

            list.push_back(ord);
        }
        return list;
    }
};