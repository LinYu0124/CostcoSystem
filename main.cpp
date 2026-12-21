#include <wx/wx.h>
#include <wx/notebook.h>
#include <wx/listctrl.h>
#include <wx/spinctrl.h>
#include <unordered_map>
#include <memory>
#include <vector>
#include <string>
#include <ctime>
#include "Entities.h"
#include "Services.h"
#include "DatabaseManager.h"

// 可控制成功或失敗/逾時的模擬金流閘道（對應圖 4-2 PaymentGateway）
class MockPaymentGateway : public IPaymentGateway {
public:
    bool simulateFailure = false;

    bool authorizePayment(const Order& order) override {
        return !simulateFailure;
    }
};

static std::string statusToChinese(OrderStatus s) {
    switch (s) {
    case OrderStatus::PENDING_PAYMENT: return "待付款 (PENDING_PAYMENT)";
    case OrderStatus::PAID:            return "已付款 (PAID)";
    case OrderStatus::PREPARING:       return "揀貨中 (PREPARING)";
    case OrderStatus::SHIPPED:         return "已出貨 (SHIPPED)";
    case OrderStatus::COMPLETED:       return "已完成 (COMPLETED)";
    case OrderStatus::CANCELLED:       return "已取消 (CANCELLED)";
    }
    return "未知";
}

class CostcoMainFrame : public wxFrame {
private:
    DatabaseManager db;
    std::unique_ptr<Member> dbMemberM8801; // 從 MySQL 載入的會員資料
    GuestAuthService authSvc;              // 對應圖 4-1：訪客驗證服務
    std::vector<std::unique_ptr<BulkProduct>> products;
    std::unordered_map<std::string, BulkProduct*> productMap;
    std::vector<Order> orderHistory;
    Cart cart;
    MockPaymentGateway pg;
    OrderService orderSvc;

    // 頂部會員狀態與登入控制
    wxStaticText* lblMemberInfo;
    wxButton* btnLogin;
    wxButton* btnLogout;

    // 分頁 1：商品選購與結帳 (CheckoutForm)
    wxChoice* choiceProduct;
    wxSpinCtrl* spinQty;
    wxTextCtrl* txtCart;
    wxTextCtrl* txtReward;
    wxCheckBox* chkFailPayment;
    wxTextCtrl* txtLog;
    wxButton* btnAddToCart;
    wxButton* btnClearCart;
    wxButton* btnCheckout;

    // 分頁 2：歷史訂單與收貨回饋 (OrderHistoryForm)
    wxListCtrl* listOrders;
    wxButton* btnRefreshOrders;
    wxButton* btnShipOrder;
    wxButton* btnCompleteOrder;

public:
    CostcoMainFrame()
        : wxFrame(nullptr, wxID_ANY, wxString::FromUTF8("Costco 線上量販購物系統"),
            wxDefaultPosition, wxSize(800, 590)),
        orderSvc(&pg) {

        wxPanel* rootPanel = new wxPanel(this);
        wxBoxSizer* rootSizer = new wxBoxSizer(wxVERTICAL);

        // 頂部列：登入狀態 + 登入/登出按鈕
        wxBoxSizer* topBar = new wxBoxSizer(wxHORIZONTAL);
        lblMemberInfo = new wxStaticText(rootPanel, wxID_ANY, wxString::FromUTF8("正在連線資料庫..."));
        btnLogin = new wxButton(rootPanel, wxID_ANY, wxString::FromUTF8("會員登入 (M8801)"));
        btnLogout = new wxButton(rootPanel, wxID_ANY, wxString::FromUTF8("登出"));
        btnLogout->Disable();
        topBar->Add(lblMemberInfo, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
        topBar->Add(btnLogin, 0, wxRIGHT, 6);
        topBar->Add(btnLogout, 0);
        rootSizer->Add(topBar, 0, wxEXPAND | wxALL, 10);

        wxNotebook* notebook = new wxNotebook(rootPanel, wxID_ANY);

        // 分頁 1：商品選購與結帳
        wxPanel* pageShop = new wxPanel(notebook);
        wxBoxSizer* shopSizer = new wxBoxSizer(wxVERTICAL);

        wxBoxSizer* addRow = new wxBoxSizer(wxHORIZONTAL);
        addRow->Add(new wxStaticText(pageShop, wxID_ANY, wxString::FromUTF8("選擇商品：")),
            0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
        choiceProduct = new wxChoice(pageShop, wxID_ANY);
        addRow->Add(choiceProduct, 1, wxRIGHT, 10);
        addRow->Add(new wxStaticText(pageShop, wxID_ANY, wxString::FromUTF8("箱數：")),
            0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
        spinQty = new wxSpinCtrl(pageShop, wxID_ANY, "1", wxDefaultPosition, wxSize(65, -1),
            wxSP_ARROW_KEYS, 1, 99, 1);
        addRow->Add(spinQty, 0, wxRIGHT, 10);
        btnAddToCart = new wxButton(pageShop, wxID_ANY, wxString::FromUTF8("加入購物車"));
        btnClearCart = new wxButton(pageShop, wxID_ANY, wxString::FromUTF8("清空"));
        addRow->Add(btnAddToCart, 0, wxRIGHT, 6);
        addRow->Add(btnClearCart, 0);
        shopSizer->Add(addRow, 0, wxEXPAND | wxALL, 10);

        shopSizer->Add(new wxStaticText(pageShop, wxID_ANY, wxString::FromUTF8("目前購物車明細：")),
            0, wxLEFT | wxRIGHT, 10);
        txtCart = new wxTextCtrl(pageShop, wxID_ANY, "", wxDefaultPosition, wxSize(-1, 95),
            wxTE_MULTILINE | wxTE_READONLY);
        shopSizer->Add(txtCart, 0, wxEXPAND | wxALL, 10);

        wxBoxSizer* checkoutRow = new wxBoxSizer(wxHORIZONTAL);
        checkoutRow->Add(new wxStaticText(pageShop, wxID_ANY, wxString::FromUTF8("欲折抵回饋金：")),
            0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
        txtReward = new wxTextCtrl(pageShop, wxID_ANY, "150", wxDefaultPosition, wxSize(90, -1));
        checkoutRow->Add(txtReward, 0, wxRIGHT, 12);

        chkFailPayment = new wxCheckBox(pageShop, wxID_ANY, wxString::FromUTF8("模擬金流失敗/逾時 (測回補)"));
        checkoutRow->Add(chkFailPayment, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);

        btnCheckout = new wxButton(pageShop, wxID_ANY, wxString::FromUTF8("確認結帳並寫入 MySQL"));
        checkoutRow->Add(btnCheckout, 0);
        shopSizer->Add(checkoutRow, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10);

        txtLog = new wxTextCtrl(pageShop, wxID_ANY, "", wxDefaultPosition, wxDefaultSize,
            wxTE_MULTILINE | wxTE_READONLY);
        shopSizer->Add(txtLog, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
        pageShop->SetSizer(shopSizer);
        notebook->AddPage(pageShop, wxString::FromUTF8("商品選購與結帳"));

        // 分頁 2：歷史訂單與收貨回饋
        wxPanel* pageOrders = new wxPanel(notebook);
        wxBoxSizer* orderSizer = new wxBoxSizer(wxVERTICAL);

        listOrders = new wxListCtrl(pageOrders, wxID_ANY, wxDefaultPosition, wxDefaultSize,
            wxLC_REPORT | wxLC_SINGLE_SEL);
        listOrders->InsertColumn(0, wxString::FromUTF8("訂單編號"), wxLIST_FORMAT_LEFT, 165);
        listOrders->InsertColumn(1, wxString::FromUTF8("狀態"), wxLIST_FORMAT_LEFT, 180);
        listOrders->InsertColumn(2, wxString::FromUTF8("小計"), wxLIST_FORMAT_RIGHT, 75);
        listOrders->InsertColumn(3, wxString::FromUTF8("多箱折扣"), wxLIST_FORMAT_RIGHT, 75);
        listOrders->InsertColumn(4, wxString::FromUTF8("實付金額"), wxLIST_FORMAT_RIGHT, 80);
        listOrders->InsertColumn(5, wxString::FromUTF8("預計回饋金"), wxLIST_FORMAT_RIGHT, 80);
        listOrders->InsertColumn(6, wxString::FromUTF8("已入帳"), wxLIST_FORMAT_CENTER, 60);
        orderSizer->Add(listOrders, 1, wxEXPAND | wxALL, 10);

        wxBoxSizer* orderBtnRow = new wxBoxSizer(wxHORIZONTAL);
        btnRefreshOrders = new wxButton(pageOrders, wxID_ANY, wxString::FromUTF8("重新整理訂單"));
        btnShipOrder = new wxButton(pageOrders, wxID_ANY, wxString::FromUTF8("模擬後台出貨 (SHIPPED)"));
        btnCompleteOrder = new wxButton(pageOrders, wxID_ANY, wxString::FromUTF8("確認收貨並領取 2% 回饋金"));
        orderBtnRow->Add(btnRefreshOrders, 0, wxRIGHT, 10);
        orderBtnRow->Add(btnShipOrder, 0, wxRIGHT, 10);
        orderBtnRow->Add(btnCompleteOrder, 0);
        orderSizer->Add(orderBtnRow, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10);
        pageOrders->SetSizer(orderSizer);
        notebook->AddPage(pageOrders, wxString::FromUTF8("歷史訂單與收貨回饋"));

        rootSizer->Add(notebook, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
        rootPanel->SetSizer(rootSizer);

        // 綁定事件
        btnLogin->Bind(wxEVT_BUTTON, &CostcoMainFrame::onLogin, this);
        btnLogout->Bind(wxEVT_BUTTON, &CostcoMainFrame::onLogout, this);
        btnAddToCart->Bind(wxEVT_BUTTON, &CostcoMainFrame::onAddToCart, this);
        btnClearCart->Bind(wxEVT_BUTTON, &CostcoMainFrame::onClearCart, this);
        btnCheckout->Bind(wxEVT_BUTTON, &CostcoMainFrame::onSubmitCheckout, this);
        btnRefreshOrders->Bind(wxEVT_BUTTON, &CostcoMainFrame::onRefreshOrders, this);
        btnShipOrder->Bind(wxEVT_BUTTON, &CostcoMainFrame::onShipOrder, this);
        btnCompleteOrder->Bind(wxEVT_BUTTON, &CostcoMainFrame::onCompleteOrder, this);

        initData();
    }

    void updateMemberHeader() {
        Member* cur = authSvc.getCurrentMember();
        if (!cur) {
            lblMemberInfo->SetLabel(wxString::FromUTF8("目前身分：一般訪客（尚未登入，可先選購商品加入購物車）"));
            btnLogin->Enable();
            btnLogout->Disable();
        }
        else {
            std::string info = "目前登入會員：" + cur->getId() +
                "（黑鑽會員）｜可用回饋金餘額：$" + wxString::Format("%.1f", cur->getRewardBalance()).ToStdString();
            lblMemberInfo->SetLabel(wxString::FromUTF8(info));
            btnLogin->Disable();
            btnLogout->Enable();
        }
    }

    void appendLog(const std::string& utf8Msg) {
        txtLog->AppendText(wxString::FromUTF8(utf8Msg) + "\n");
    }

    void refreshCartView() {
        txtCart->Clear();
        const auto& items = cart.getItems();
        if (items.empty()) {
            txtCart->AppendText(wxString::FromUTF8("（購物車目前是空的）"));
            return;
        }
        for (const auto& item : items) {
            auto it = productMap.find(item.itemNumber);
            if (it != productMap.end()) {
                BulkProduct* p = it->second;
                std::string line = item.itemNumber + "｜" + p->getName() +
                    " × " + std::to_string(item.quantity) + " 箱\n";
                txtCart->AppendText(wxString::FromUTF8(line));
            }
        }
    }

    void refreshOrdersList() {
        listOrders->DeleteAllItems();
        Member* cur = authSvc.getCurrentMember();
        if (!cur) return;
        orderHistory = db.loadOrdersByMember(cur->getId());
        for (size_t i = 0; i < orderHistory.size(); ++i) {
            const auto& ord = orderHistory[i];
            long idx = listOrders->InsertItem(static_cast<long>(i), wxString::FromUTF8(ord.orderId));
            listOrders->SetItem(idx, 1, wxString::FromUTF8(statusToChinese(ord.status)));
            listOrders->SetItem(idx, 2, wxString::Format("%.0f", ord.subtotal));
            listOrders->SetItem(idx, 3, wxString::Format("%.0f", ord.bulkDiscount));
            listOrders->SetItem(idx, 4, wxString::Format("%.0f", ord.finalAmount));
            listOrders->SetItem(idx, 5, wxString::Format("%.1f", ord.earnedReward));
            listOrders->SetItem(idx, 6, wxString::FromUTF8(ord.rewardIssued ? "是" : "否"));
        }
    }

    void initData() {
        if (!db.connect()) {
            lblMemberInfo->SetLabel(wxString::FromUTF8("[錯誤] 無法連線至 Docker MySQL (costco_db)"));
            btnLogin->Disable();
            btnAddToCart->Disable();
            btnCheckout->Disable();
            return;
        }
        dbMemberM8801 = db.loadMember("M8801");
        products = db.loadAllProducts();
        choiceProduct->Clear();
        for (auto& p : products) {
            productMap[p->getItemNumber()] = p.get();
            std::string label = p->getItemNumber() + " - " + p->getName() +
                " ($" + std::to_string((int)p->getUnitPrice()) + ")";
            choiceProduct->Append(wxString::FromUTF8(label));
        }
        if (choiceProduct->GetCount() > 0) choiceProduct->SetSelection(0);

        updateMemberHeader();
        refreshCartView();
        appendLog("[系統] 已連線至 costco_db，載入商品數：" + std::to_string(products.size()));
        appendLog("[提示] 目前為「一般訪客」模式，可先加購物車，結帳前請先登入。");
    }

    void onLogin(wxCommandEvent&) {
        if (!dbMemberM8801) return;
        Member* m = authSvc.login(dbMemberM8801.get(), "ming@costco.test", "123456");
        if (m) {
            authSvc.bindGuestCart(cart, m->getId());
            updateMemberHeader();
            refreshOrdersList();
            appendLog("[Auth] 會員 " + m->getId() + " 登入成功，已執行 bindGuestCart() 綁定訪客購物車！");
        }
    }

    void onLogout(wxCommandEvent&) {
        authSvc.logout();
        updateMemberHeader();
        listOrders->DeleteAllItems();
        appendLog("[Auth] 已登出，切回一般訪客模式。");
    }

    void onAddToCart(wxCommandEvent&) {
        int sel = choiceProduct->GetSelection();
        if (sel == wxNOT_FOUND || sel >= (int)products.size()) return;

        BulkProduct* p = products[sel].get();
        int qty = spinQty->GetValue();

        if (!cart.addItem(*p, qty)) {
            wxMessageBox(wxString::FromUTF8("加入失敗！請檢查是否超過單筆限購上限或可售庫存不足。"),
                wxString::FromUTF8("限購／庫存防呆"), wxOK | wxICON_WARNING, this);
            return;
        }
        refreshCartView();
        appendLog("[購物車] 已加入 " + p->getName() + " × " + std::to_string(qty) + " 箱");
    }

    void onClearCart(wxCommandEvent&) {
        cart.clear();
        refreshCartView();
        appendLog("[購物車] 已清空購物車");
    }

    void onSubmitCheckout(wxCommandEvent&) {
        // 圖 4-1 階段二：攔截未登入訪客
        Member* cur = authSvc.getCurrentMember();
        if (!cur) {
            wxMessageBox(wxString::FromUTF8("請先登入付費會員以進行結帳！\n（請點擊右上角「會員登入 (M8801)」）"),
                wxString::FromUTF8("BR-01 會員限制"), wxOK | wxICON_INFORMATION, this);
            return;
        }
        if (cart.getItems().empty()) {
            wxMessageBox(wxString::FromUTF8("購物車是空的，請先加入商品！"),
                wxString::FromUTF8("提示"), wxOK | wxICON_INFORMATION, this);
            return;
        }

        double useReward = 0.0;
        txtReward->GetValue().ToDouble(&useReward);
        pg.simulateFailure = chkFailPayment->GetValue();

        try {
            std::string orderId = "COS-UI-" + std::to_string(std::time(nullptr));
            Order ord = orderSvc.checkout(*cur, cart, productMap, nullptr,
                useReward, "2026-12-22", orderId);
            // 同步寫入訂單、會員回饋金餘額與商品預扣庫存至 MySQL
            db.saveOrder(ord);
            db.updateMemberReward(cur->getId(), cur->getRewardBalance());
            for (const auto& item : ord.items) {
                BulkProduct* p = productMap[item.itemNumber];
                if (p) db.updateProductStock(p->getItemNumber(), p->getStockQty(), p->getReservedQty());
            }

            cart.clear();
            refreshCartView();
            updateMemberHeader();
            refreshOrdersList();

            appendLog("--------------------------------");
            appendLog("[結帳成功] 訂單編號：" + ord.orderId + "（已預扣庫存並轉為 PAID）");
            appendLog("小計：" + std::to_string((int)ord.subtotal) +
                "｜多箱折扣：" + std::to_string((int)ord.bulkDiscount) +
                "｜折抵回饋金：" + std::to_string((int)ord.rewardUsed) +
                "｜實付金額：" + std::to_string((int)ord.finalAmount));
        }
        catch (const std::exception& e) {
            // 金流失敗或預扣失敗時，OrderService 已回補記憶體內的庫存與回饋金
            appendLog("[結帳中止／回補] " + std::string(e.what()));
            wxMessageBox(wxString::FromUTF8(e.what()), wxString::FromUTF8("結帳失敗（已執行回補）"),
                wxOK | wxICON_ERROR, this);
        }
    }

    void onRefreshOrders(wxCommandEvent&) { refreshOrdersList(); }

    long getSelectedOrderIndex() {
        return listOrders->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
    }

    void onShipOrder(wxCommandEvent&) {
        long idx = getSelectedOrderIndex();
        if (idx == -1) {
            wxMessageBox(wxString::FromUTF8("請先點選一筆訂單！"), wxString::FromUTF8("提示"));
            return;
        }
        Order& ord = orderHistory[idx];
        if (ord.status == OrderStatus::CANCELLED || ord.status == OrderStatus::COMPLETED) {
            wxMessageBox(wxString::FromUTF8("此訂單已結案，無法出貨！"), wxString::FromUTF8("狀態限制"));
            return;
        }
        ord.status = OrderStatus::SHIPPED;
        db.updateOrderStatus(ord);
        refreshOrdersList();
        wxMessageBox(wxString::FromUTF8("訂單已更新為「已出貨 (SHIPPED)」！"), wxString::FromUTF8("出貨成功"));
    }

    void onCompleteOrder(wxCommandEvent&) {
        Member* cur = authSvc.getCurrentMember();
        if (!cur) return;
        long idx = getSelectedOrderIndex();
        if (idx == -1) {
            wxMessageBox(wxString::FromUTF8("請先點選一筆已出貨的訂單！"), wxString::FromUTF8("提示"));
            return;
        }
        Order& ord = orderHistory[idx];
        try {
            if (orderSvc.completeOrder(ord, *cur)) {
                db.updateOrderStatus(ord);
                db.updateMemberReward(cur->getId(), cur->getRewardBalance());
                updateMemberHeader();
                refreshOrdersList();
                wxMessageBox(wxString::FromUTF8("確認收貨成功！已發放 2% 回饋金：$") +
                    wxString::Format("%.1f", ord.earnedReward),
                    wxString::FromUTF8("完成訂單"));
            }
        }
        catch (const std::exception& e) {
            wxMessageBox(wxString::FromUTF8(e.what()), wxString::FromUTF8("無法確認收貨"),
                wxOK | wxICON_WARNING, this);
        }
    }
};

class CostcoApp : public wxApp {
public:
    bool OnInit() override {
        CostcoMainFrame* frame = new CostcoMainFrame();
        frame->Show(true);
        return true;
    }
};

wxIMPLEMENT_APP(CostcoApp);