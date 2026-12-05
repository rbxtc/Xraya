#pragma once
//
// Editor dialog for a single routing rule.

#include "ui/M3.h"

class QLabel;
class QLineEdit;
class QScrollArea;
class QVBoxLayout;
class RoutingRuleStore;

class RoutingRulesDialog : public M3::Dialog
{
    Q_OBJECT

public:
    explicit RoutingRulesDialog(RoutingRuleStore *store, QWidget *parent = nullptr);

private:
    void buildUi();
    void rebuildList();
    void addRule();

    RoutingRuleStore *m_store = nullptr;
    QVBoxLayout *m_listLayout = nullptr;
    QScrollArea *m_scroll = nullptr;
    M3::Dropdown *m_kind = nullptr;
    QLineEdit *m_value = nullptr;
    M3::Dropdown *m_target = nullptr;
    QLabel *m_hint = nullptr;
};
