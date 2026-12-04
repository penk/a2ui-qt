// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "surface.h"
#include <array>
#include <map>
#include <set>
#include <vector>

namespace a2ui::detail {
// Owner-thread index. Missing targets have entries too, so defining one only
// visits its incoming edges, not every reference in the surface.
class ComponentGraph {
public:
    static void validateUpdate(const SurfaceComponentsModel &, const QList<ComponentModel> &,
                               const ValidationConfig &, bool indexScope);
    void changed(const QString &id) { m_dirty.insert(id); }
    bool synchronize(const SurfaceComponentsModel &);
    bool accepts(const QList<ComponentModel> &, const ValidationConfig &, bool indexScope);
    void validate(const QList<ComponentModel> &, const ValidationConfig &, bool indexScope);
    static void validateUnindexed(const SurfaceComponentsModel &, const QList<ComponentModel> &,
                                  const ValidationConfig &, bool indexScope);

private:
    struct Definition {
        ComponentModel component;
        QList<ComponentReference> edges;
        bool index = false;
    };
    struct Node {
        std::shared_ptr<const Definition> definition;
        std::map<QString, std::set<qsizetype>> incoming;
        std::array<int, 52> childHeights{};
        int height = 0;
        int reachableInputs = 0, normalInputs = 0;
        bool reachable = false, normal = false;
    };
    // Only the fields/edges actually changed are journaled. In particular a
    // parent's large child list and reverse-edge map are never copied here.
    class Transaction {
    public:
        explicit Transaction(ComponentGraph &graph) : graph(graph) {}
        ~Transaction();
        template<class T> void set(T &field, T value) {
            if (field == value) return;
            undo.emplace_back([&field, old = field] { field = old; });
            field = std::move(value);
        }
        template<class T> void member(std::set<T> &set, T value, bool present) {
            if (set.contains(value) == present) return;
            if (present) {
                undo.emplace_back([&set, value] { set.erase(value); });
                set.insert(std::move(value));
            } else {
                // Retain extracted tree nodes: rollback must not allocate
                // while unwinding a failed candidate (including bad_alloc).
                auto saved = std::make_shared<typename std::set<T>::node_type>();
                undo.emplace_back([&set, saved] { set.insert(std::move(*saved)); });
                *saved = set.extract(value);
            }
        }
        void addIncoming(Node &, const QString &, qsizetype);
        void removeIncoming(Node &, const QString &, qsizetype);
        void commit() { undo.clear(); }
        ComponentGraph &graph;
        std::vector<std::function<void()>> undo;
        std::set<QString> touched;
    };
    using Edge = std::pair<QString, qsizetype>;
    bool update(const std::map<QString, std::shared_ptr<const Definition>> &, Transaction &);
    void edge(const Edge &, bool attach, Transaction &);
    template<class F> void changeNode(const QString &id, Node &node, Transaction &t, F change) {
        const auto orphan = [&] { return node.definition && !node.reachable ? 1 : 0; };
        const auto index = [&] { return node.definition && node.definition->index && node.normal ? 1 : 0; };
        const int beforeIndex = index();
        change();
        t.member(m_orphans, id, bool(orphan()));
        t.set(m_indexErrors, m_indexErrors + index() - beforeIndex);
    }
    void diagnose(const ValidationConfig &, const QMap<QString, qsizetype> &, bool indexScope, bool topology) const;
    static std::shared_ptr<const Definition> definition(const ComponentModel &);
    static bool composition(const ComponentModel &, const ComponentModel &);
    std::map<QString, Node> m_nodes;
    std::set<QString> m_dirty;
    std::set<Edge> m_dangling, m_compositionErrors;
    std::set<QString> m_orphans;
    int m_indexErrors = 0, m_overdepth = 0;
    bool m_initialized = false;
};
}
