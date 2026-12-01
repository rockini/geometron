#pragma once

// R-tree statico "impacchettato" (Sort-Tile-Recursive) su rettangoli.
//
// Viene costruito una volta e poi e' di sola lettura: le query sono thread-safe
// e l'albero puo' essere condiviso tra i thread OpenMP senza copie.
// (L'STRtree di GEOS costruisce l'albero in modo pigro alla prima query e non
// garantisce query concorrenti: per questo per gli indici condivisi usiamo questo.)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace geometron::algo {

struct Box {
    double minx = 0, miny = 0, maxx = 0, maxy = 0;

    static Box of_segment(double x0, double y0, double x1, double y1) {
        return Box{ std::min(x0, x1), std::min(y0, y1), std::max(x0, x1), std::max(y0, y1) };
    }
    Box expanded(double d) const { return Box{ minx - d, miny - d, maxx + d, maxy + d }; }
    bool intersects(const Box& o) const {
        return !(o.minx > maxx || o.maxx < minx || o.miny > maxy || o.maxy < miny);
    }
    void include(const Box& o) {
        minx = std::min(minx, o.minx); miny = std::min(miny, o.miny);
        maxx = std::max(maxx, o.maxx); maxy = std::max(maxy, o.maxy);
    }
};

class BoxTree {
public:
    static constexpr size_t kNodeCapacity = 16;

    BoxTree() = default;
    explicit BoxTree(const std::vector<Box>& boxes) { build(boxes); }

    void build(const std::vector<Box>& boxes) {
        items_ = boxes;
        nodes_.clear();
        levels_.clear();
        if (items_.empty()) return;

        // Livello foglia: raggruppa gli item
        std::vector<uint32_t> order(items_.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<uint32_t>(i);
        str_sort(order, [&](uint32_t i) { return items_[i]; });
        perm_ = order;

        size_t level_begin = 0;
        for (size_t i = 0; i < perm_.size(); i += kNodeCapacity) {
            Node n;
            n.first = static_cast<uint32_t>(i);
            n.count = static_cast<uint32_t>(std::min(kNodeCapacity, perm_.size() - i));
            n.leaf = true;
            n.box = items_[perm_[i]];
            for (uint32_t k = 1; k < n.count; ++k) n.box.include(items_[perm_[i + k]]);
            nodes_.push_back(n);
        }
        levels_.push_back(level_begin);

        // Livelli interni fino alla radice
        size_t level_end = nodes_.size();
        while (level_end - level_begin > 1) {
            std::vector<uint32_t> children;
            for (size_t i = level_begin; i < level_end; ++i) children.push_back(static_cast<uint32_t>(i));
            str_sort(children, [&](uint32_t i) { return nodes_[i].box; });
            // I figli di un nodo interno devono essere contigui: si riordina il livello.
            std::vector<Node> reordered;
            reordered.reserve(children.size());
            for (uint32_t c : children) reordered.push_back(nodes_[c]);
            std::copy(reordered.begin(), reordered.end(), nodes_.begin() + static_cast<std::ptrdiff_t>(level_begin));

            const size_t new_begin = nodes_.size();
            for (size_t i = level_begin; i < level_end; i += kNodeCapacity) {
                Node n;
                n.first = static_cast<uint32_t>(i);
                n.count = static_cast<uint32_t>(std::min(kNodeCapacity, level_end - i));
                n.leaf = false;
                n.box = nodes_[i].box;
                for (uint32_t k = 1; k < n.count; ++k) n.box.include(nodes_[i + k].box);
                nodes_.push_back(n);
            }
            level_begin = new_begin;
            level_end = nodes_.size();
            levels_.push_back(level_begin);
        }
    }

    bool empty() const { return items_.empty(); }
    size_t size() const { return items_.size(); }
    const Box& item_box(size_t i) const { return items_[i]; }

    // Chiama f(indice_item) per ogni item il cui rettangolo interseca q.
    template <class F>
    void query(const Box& q, F&& f) const {
        if (nodes_.empty()) return;
        uint32_t stack[64 * kNodeCapacity];
        size_t sp = 0;
        stack[sp++] = static_cast<uint32_t>(nodes_.size() - 1);    // radice
        while (sp) {
            const Node& n = nodes_[stack[--sp]];
            if (!n.box.intersects(q)) continue;
            if (n.leaf) {
                for (uint32_t k = 0; k < n.count; ++k) {
                    const uint32_t it = perm_[n.first + k];
                    if (items_[it].intersects(q)) f(static_cast<size_t>(it));
                }
            }
            else {
                for (uint32_t k = 0; k < n.count; ++k) stack[sp++] = n.first + k;
            }
        }
    }

private:
    struct Node {
        Box box;
        uint32_t first = 0, count = 0;
        bool leaf = true;
    };

    template <class GetBox>
    static void str_sort(std::vector<uint32_t>& idx, GetBox box) {
        const size_t n = idx.size();
        const size_t leaves = (n + kNodeCapacity - 1) / kNodeCapacity;
        const size_t slices = std::max<size_t>(1, static_cast<size_t>(std::ceil(std::sqrt(double(leaves)))));
        const size_t per_slice = slices * kNodeCapacity;
        auto cx = [&](uint32_t i) { const Box b = box(i); return b.minx + b.maxx; };
        auto cy = [&](uint32_t i) { const Box b = box(i); return b.miny + b.maxy; };
        std::stable_sort(idx.begin(), idx.end(), [&](uint32_t a, uint32_t b) { return cx(a) < cx(b); });
        for (size_t s = 0; s < n; s += per_slice) {
            auto b = idx.begin() + static_cast<std::ptrdiff_t>(s);
            auto e = idx.begin() + static_cast<std::ptrdiff_t>(std::min(n, s + per_slice));
            std::stable_sort(b, e, [&](uint32_t a, uint32_t c) { return cy(a) < cy(c); });
        }
    }

    std::vector<Box> items_;
    std::vector<uint32_t> perm_;
    std::vector<Node> nodes_;
    std::vector<size_t> levels_;
};

} // namespace geometron::algo
