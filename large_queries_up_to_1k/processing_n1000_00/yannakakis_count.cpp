// yannakakis_count.cpp — exact COUNT(*) of an alpha-acyclic join query by
// bottom-up (Yannakakis-style) count aggregation along a join tree.
//
// Standalone, no dependencies. Reads:
//   1. the query          (query.sql with single-equality JOIN conditions)
//   2. the join tree      (lines "rC -> rP (vid=Vxx)", header "=== ... root=rX ===")
//      or the literal --tree-from-query (uses the query graph itself as the tree)
//   3. a data directory   (one <rel>.csv per relation, with header row)
//
// usage: yannakakis_count <query.sql> <tree.txt|--tree-from-query> <data_dir|--validate-only>
// build: clang++ -O2 -std=c++17 -o yannakakis_count yannakakis_count.cpp
//
// The exact count vastly overflows int64/double (~10^400+ here), so tuple weights
// are exact big integers (base-1e9 limbs; only +, *, and decimal printing needed).
//
// Before computing, the program re-derives the join variables from the query via
// union-find and verifies the tree is a valid join tree (every edge's bag
// intersection is exactly one variable; running intersection property). It aborts
// loudly on any violation, so a wrong tree can never silently produce a count.

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

[[noreturn]] static void die(const std::string &msg) {
    std::cerr << "ERROR: " << msg << "\n";
    exit(1);
}

// ---------------------------------------------------------------- big integers
static const uint32_t BASE = 1000000000u;   // 1e9 per limb, little-endian; empty == 0

struct Big { std::vector<uint32_t> d; };

static inline bool isZero(const Big &a) { return a.d.empty(); }

static void addInto(Big &a, const Big &b) {
    if (b.d.empty()) return;
    if (a.d.size() < b.d.size()) a.d.resize(b.d.size(), 0);
    uint64_t carry = 0;
    size_t i = 0;
    for (; i < b.d.size(); ++i) {
        uint64_t t = (uint64_t)a.d[i] + b.d[i] + carry;
        a.d[i] = (uint32_t)(t % BASE);
        carry = t / BASE;
    }
    for (; carry && i < a.d.size(); ++i) {
        uint64_t t = (uint64_t)a.d[i] + carry;
        a.d[i] = (uint32_t)(t % BASE);
        carry = t / BASE;
    }
    if (carry) a.d.push_back((uint32_t)carry);
}

static Big mul(const Big &a, const Big &b) {
    if (a.d.empty() || b.d.empty()) return {};
    Big r;
    r.d.assign(a.d.size() + b.d.size(), 0);
    for (size_t i = 0; i < a.d.size(); ++i) {
        uint64_t ai = a.d[i], carry = 0;
        for (size_t j = 0; j < b.d.size(); ++j) {
            uint64_t t = r.d[i + j] + ai * b.d[j] + carry;   // < 2^63, no overflow
            r.d[i + j] = (uint32_t)(t % BASE);
            carry = t / BASE;
        }
        r.d[i + b.d.size()] = (uint32_t)carry;               // slot untouched so far
    }
    while (!r.d.empty() && r.d.back() == 0) r.d.pop_back();
    return r;
}

static std::string dec(const Big &a) {
    if (a.d.empty()) return "0";
    std::string s = std::to_string(a.d.back());
    char buf[16];
    for (size_t i = a.d.size() - 1; i-- > 0;) {
        snprintf(buf, sizeof buf, "%09u", a.d[i]);
        s += buf;
    }
    return s;
}

// ------------------------------------------------------------------ query parse
struct Rel {
    std::string name;
    std::vector<std::string> cols;                 // condition columns only
    std::unordered_map<std::string, int> colId;
    std::vector<int> varOf;                        // dense variable id per column
    std::vector<int> bag;                          // sorted distinct variable ids
    std::vector<std::vector<int32_t>> data;        // per column, loaded from CSV
    int nrows = 0;
};

static std::vector<Rel> rels;
static std::unordered_map<std::string, int> relIdOf;
static std::vector<std::array<int, 4>> conds;      // (rel,col, rel,col)
static int nVars = 0;

static std::string upper(std::string s) {
    for (char &c : s) c = (char)toupper((unsigned char)c);
    return s;
}

static void parseQuery(const std::string &path) {
    std::ifstream f(path);
    if (!f) die("cannot open query file: " + path);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();

    // tokens: identifiers [A-Za-z0-9_]+, plus '.' and '=' — all else is whitespace
    std::vector<std::string> t;
    for (size_t i = 0; i < text.size();) {
        char c = text[i];
        if (isalnum((unsigned char)c) || c == '_') {
            size_t j = i;
            while (j < text.size() && (isalnum((unsigned char)text[j]) || text[j] == '_')) ++j;
            t.emplace_back(text.substr(i, j - i));
            i = j;
        } else if (c == '.' || c == '=') {
            t.emplace_back(1, c);
            ++i;
        } else ++i;
    }

    for (size_t k = 0; k + 1 < t.size(); ++k) {
        std::string kw = upper(t[k]);
        if (kw == "FROM" || kw == "JOIN") {
            const std::string &r = t[k + 1];
            if (relIdOf.count(r)) die("relation listed twice in query: " + r);
            relIdOf[r] = (int)rels.size();
            rels.push_back({});
            rels.back().name = r;
        }
    }
    if (rels.empty()) die("no relations found in query");

    auto colRef = [](int r, const std::string &c) -> int {
        auto it = rels[r].colId.find(c);
        if (it != rels[r].colId.end()) return it->second;
        int id = (int)rels[r].cols.size();
        rels[r].colId[c] = id;
        rels[r].cols.push_back(c);
        return id;
    };
    auto isIdent = [&](const std::string &s) { return s != "." && s != "="; };
    for (size_t k = 0; k + 6 < t.size(); ++k) {
        if (t[k + 1] == "." && t[k + 3] == "=" && t[k + 5] == "." &&
            isIdent(t[k]) && isIdent(t[k + 2]) && isIdent(t[k + 4]) && isIdent(t[k + 6])) {
            auto a = relIdOf.find(t[k]), b = relIdOf.find(t[k + 4]);
            if (a == relIdOf.end()) die("condition references unknown relation: " + t[k]);
            if (b == relIdOf.end()) die("condition references unknown relation: " + t[k + 4]);
            conds.push_back({a->second, colRef(a->second, t[k + 2]),
                             b->second, colRef(b->second, t[k + 6])});
        }
    }
    if (conds.empty()) die("no join conditions found in query");
}

// union-find over (relation, column) occurrences -> dense variable ids and bags
static void buildVars() {
    std::vector<int> off(rels.size() + 1, 0);
    for (size_t r = 0; r < rels.size(); ++r)
        off[r + 1] = off[r] + (int)rels[r].cols.size();
    std::vector<int> uf(off.back());
    for (size_t i = 0; i < uf.size(); ++i) uf[i] = (int)i;
    auto find = [&](int x) {
        while (uf[x] != x) { uf[x] = uf[uf[x]]; x = uf[x]; }
        return x;
    };
    for (auto &c : conds) uf[find(off[c[0]] + c[1])] = find(off[c[2]] + c[3]);

    std::unordered_map<int, int> dense;
    for (size_t r = 0; r < rels.size(); ++r) {
        rels[r].varOf.resize(rels[r].cols.size());
        for (size_t c = 0; c < rels[r].cols.size(); ++c) {
            int root = find(off[r] + (int)c);
            auto it = dense.find(root);
            if (it == dense.end()) it = dense.emplace(root, (int)dense.size()).first;
            rels[r].varOf[c] = it->second;
        }
        rels[r].bag = rels[r].varOf;
        std::sort(rels[r].bag.begin(), rels[r].bag.end());
        for (size_t c = 1; c < rels[r].bag.size(); ++c)
            if (rels[r].bag[c] == rels[r].bag[c - 1])
                die("relation " + rels[r].name + " has two columns in the same variable "
                    "class; this needs an intra-row filter, which this minimal tool "
                    "deliberately does not implement");
    }
    nVars = (int)dense.size();
}

// -------------------------------------------------------------------- join tree
static std::vector<int> parentOf, order;           // parent[node], BFS order from root
static std::vector<std::vector<int>> childrenOf;
static std::vector<std::string> vidOf;             // per node: vid of edge to parent
static std::vector<int> upCol, downCol;            // per node: edge column in it / in parent
static int rootId = -1;

static void addTreeEdge(const std::string &c, const std::string &p, const std::string &vid) {
    auto ci = relIdOf.find(c), pi = relIdOf.find(p);
    if (ci == relIdOf.end()) die("tree references relation not in query: " + c);
    if (pi == relIdOf.end()) die("tree references relation not in query: " + p);
    if (parentOf[ci->second] != -1) die("tree lists two parents for " + c);
    parentOf[ci->second] = pi->second;
    vidOf[ci->second] = vid;
}

static void parseTree(const std::string &path) {
    std::ifstream f(path);
    if (!f) die("cannot open tree file: " + path);
    parentOf.assign(rels.size(), -1);
    vidOf.assign(rels.size(), "");
    std::string line, headerRoot;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find("===") != std::string::npos) {       // header; may name the root
            size_t r = line.find("root=");
            if (r != std::string::npos) {
                size_t e = r + 5;
                while (e < line.size() && (isalnum((unsigned char)line[e]) || line[e] == '_')) ++e;
                headerRoot = line.substr(r + 5, e - r - 5);
            }
            continue;
        }
        size_t arrow = line.find(" -> ");
        if (arrow == std::string::npos) {
            if (line.find_first_not_of(" \t") != std::string::npos)
                die("unparseable tree line: " + line);
            continue;
        }
        std::string child = line.substr(0, arrow);
        std::string rest = line.substr(arrow + 4);
        std::string vid;
        size_t v = rest.find(" (vid=");
        if (v != std::string::npos) {
            size_t close = rest.find(')', v);
            if (close == std::string::npos) die("unparseable tree line: " + line);
            vid = rest.substr(v + 6, close - v - 6);
            rest = rest.substr(0, v);
        }
        addTreeEdge(child, rest, vid);
    }
    std::vector<int> roots;
    for (size_t i = 0; i < rels.size(); ++i)
        if (parentOf[i] == -1) roots.push_back((int)i);
    if (roots.size() != 1) die("tree has " + std::to_string(roots.size()) + " roots (expected 1)");
    rootId = roots[0];
    if (!headerRoot.empty() && rels[rootId].name != headerRoot)
        die("header says root=" + headerRoot + " but edge list implies " + rels[rootId].name);
}

// --tree-from-query: the query graph itself (valid join tree for generated fk-tree
// queries; validate() re-checks the required properties either way)
static void treeFromQuery() {
    parentOf.assign(rels.size(), -1);
    vidOf.assign(rels.size(), "");
    std::vector<std::vector<int>> adj(rels.size());
    std::unordered_map<int64_t, bool> seen;
    for (auto &c : conds) {
        int a = c[0], b = c[2];
        if (a == b) die("self-join condition on " + rels[a].name);
        int64_t key = (int64_t)std::min(a, b) * (int64_t)rels.size() + std::max(a, b);
        if (seen.count(key)) die("query graph has parallel edges; not usable as a tree");
        seen[key] = true;
        adj[a].push_back(b);
        adj[b].push_back(a);
    }
    if (conds.size() != rels.size() - 1)
        die("query graph is not a tree: " + std::to_string(conds.size()) + " edges for " +
            std::to_string(rels.size()) + " relations");
    rootId = 0;                                    // the FROM relation
    std::vector<int> stack{rootId}, seenNode(rels.size(), 0);
    seenNode[rootId] = 1;
    parentOf[rootId] = -1;
    int reached = 1;
    while (!stack.empty()) {
        int u = stack.back();
        stack.pop_back();
        for (int v : adj[u])
            if (!seenNode[v]) {
                seenNode[v] = 1;
                parentOf[v] = u;
                stack.push_back(v);
                ++reached;
            }
    }
    if (reached != (int)rels.size()) die("query graph is disconnected");
    parentOf[rootId] = -1;
}

static int soleColOfVar(int r, int var, const char *side) {
    for (size_t c = 0; c < rels[r].varOf.size(); ++c)
        if (rels[r].varOf[c] == var) return (int)c;
    die(std::string("internal: variable missing on ") + side + " of edge at " + rels[r].name);
}

static void validate() {
    // BFS order (children before parents when reversed)
    childrenOf.assign(rels.size(), {});
    for (size_t i = 0; i < rels.size(); ++i)
        if ((int)i != rootId) childrenOf[parentOf[i]].push_back((int)i);
    order.assign(1, rootId);
    for (size_t k = 0; k < order.size(); ++k)
        for (int c : childrenOf[order[k]]) order.push_back(c);
    if (order.size() != rels.size()) die("tree is not connected (cycle among edges?)");

    // every edge's bag intersection must be exactly one variable
    upCol.assign(rels.size(), -1);
    downCol.assign(rels.size(), -1);
    for (size_t c = 0; c < rels.size(); ++c) {
        if ((int)c == rootId) continue;
        int p = parentOf[c];
        std::vector<int> isec;
        std::set_intersection(rels[c].bag.begin(), rels[c].bag.end(),
                              rels[p].bag.begin(), rels[p].bag.end(),
                              std::back_inserter(isec));
        if (isec.size() != 1)
            die("tree edge " + rels[c].name + " -> " + rels[p].name + " shares " +
                std::to_string(isec.size()) + " variables (need exactly 1)");
        upCol[c] = soleColOfVar((int)c, isec[0], "child");
        downCol[c] = soleColOfVar(p, isec[0], "parent");
    }

    // running intersection property: each variable's relations form a connected subtree
    std::vector<std::vector<int>> nodesOfVar(nVars);
    for (size_t r = 0; r < rels.size(); ++r)
        for (int v : rels[r].bag) nodesOfVar[v].push_back((int)r);
    std::vector<int> stamp(rels.size(), -1);
    for (int v = 0; v < nVars; ++v) {
        for (int n : nodesOfVar[v]) stamp[n] = v;
        int tops = 0;
        for (int n : nodesOfVar[v])
            if (n == rootId || stamp[parentOf[n]] != v) ++tops;
        if (tops != 1)
            die("running intersection property violated for a variable spanning " +
                std::to_string(nodesOfVar[v].size()) + " relations (subtree splits into " +
                std::to_string(tops) + " components) — not a valid join tree");
    }

    // vid labels (if present) must correspond 1-1 to the derived variables
    std::unordered_map<std::string, int> vid2var;
    std::unordered_map<int, std::string> var2vid;
    bool haveVids = false;
    for (size_t c = 0; c < rels.size(); ++c) {
        if ((int)c == rootId || vidOf[c].empty()) continue;
        haveVids = true;
        int var = rels[c].varOf[upCol[c]];
        auto a = vid2var.find(vidOf[c]);
        if (a != vid2var.end() && a->second != var)
            die("vid " + vidOf[c] + " labels edges of two different variables");
        auto b = var2vid.find(var);
        if (b != var2vid.end() && b->second != vidOf[c])
            die("one variable carries two vid labels: " + b->second + " and " + vidOf[c]);
        vid2var[vidOf[c]] = var;
        var2vid[var] = vidOf[c];
    }
    std::cerr << "validation: join tree OK — " << rels.size() << " relations, "
              << conds.size() << " conditions, " << nVars << " variables; "
              << "single-variable edges; running intersection property holds; "
              << (haveVids ? "vid labels consistent (" + std::to_string(vid2var.size()) +
                             " distinct)"
                           : "no vid labels")
              << "\n";
}

// -------------------------------------------------------------------- CSV load
static void loadCSVs(const std::string &dir) {
    for (auto &R : rels) {
        std::string path = dir + "/" + R.name + ".csv";
        std::ifstream f(path);
        if (!f) die("cannot open data file: " + path);
        std::string line;
        if (!std::getline(f, line)) die("empty data file: " + path);
        if (!line.empty() && line.back() == '\r') line.pop_back();

        std::vector<std::string> hdr;
        for (size_t i = 0, j; i <= line.size(); i = j + 1) {
            j = line.find(',', i);
            if (j == std::string::npos) j = line.size();
            hdr.push_back(line.substr(i, j - i));
            if (j == line.size()) break;
        }
        std::vector<int> slot(hdr.size(), -1);     // csv field -> our column index
        for (size_t c = 0; c < R.cols.size(); ++c) {
            auto it = std::find(hdr.begin(), hdr.end(), R.cols[c]);
            if (it == hdr.end()) die(path + ": missing column " + R.cols[c]);
            slot[it - hdr.begin()] = (int)c;
        }
        R.data.assign(R.cols.size(), {});

        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            size_t field = 0, i = 0;
            while (true) {
                size_t j = line.find(',', i);
                size_t end = (j == std::string::npos) ? line.size() : j;
                if (field >= hdr.size()) die(path + ": too many fields in a row");
                if (slot[field] >= 0) {
                    if (end == i) die(path + ": empty value (NULL?) in column " + hdr[field]);
                    int32_t v = 0;
                    for (size_t k = i; k < end; ++k) {
                        if (!isdigit((unsigned char)line[k]))
                            die(path + ": non-integer value '" + line.substr(i, end - i) + "'");
                        v = v * 10 + (line[k] - '0');
                    }
                    R.data[slot[field]].push_back(v);
                }
                ++field;
                if (j == std::string::npos) break;
                i = j + 1;
            }
            if (field != hdr.size()) die(path + ": row with too few fields");
            ++R.nrows;
        }
        if (R.nrows == 0) std::cerr << "note: " << R.name << " is empty\n";
    }
}

// --------------------------------------------------------------------- compute
static Big answer;
static long long nMults = 0, rootNonzero = 0;

static void compute() {
    std::vector<std::vector<Big>> S(rels.size());  // message from node to its parent
    for (size_t k = order.size(); k-- > 0;) {
        int u = order[k];
        Rel &R = rels[u];
        std::vector<Big> w(R.nrows, Big{{1u}});
        for (int c : childrenOf[u]) {
            std::vector<Big> Sc;
            Sc.swap(S[c]);                          // consume and free
            const std::vector<int32_t> &vals = R.data[downCol[c]];
            for (int i = 0; i < R.nrows; ++i) {
                if (isZero(w[i])) continue;
                int32_t v = vals[i];
                if (v < 0 || (size_t)v >= Sc.size() || isZero(Sc[v]))
                    w[i].d.clear();
                else {
                    w[i] = mul(w[i], Sc[v]);
                    ++nMults;
                }
            }
        }
        if (u == rootId) {
            for (Big &x : w) {
                if (!isZero(x)) ++rootNonzero;
                addInto(answer, x);
            }
        } else {
            const std::vector<int32_t> &vals = R.data[upCol[u]];
            int32_t maxv = 0;
            for (int32_t v : vals) maxv = std::max(maxv, v);
            S[u].assign((size_t)maxv + 1, Big{});
            for (int i = 0; i < R.nrows; ++i)
                if (!isZero(w[i])) addInto(S[u][vals[i]], w[i]);
        }
        R.data.clear();
        R.data.shrink_to_fit();
    }
}

// ------------------------------------------------------------------------ main
int main(int argc, char **argv) {
    if (argc != 4) {
        std::cerr << "usage: " << argv[0]
                  << " <query.sql> <tree.txt|--tree-from-query> <data_dir|--validate-only>\n";
        return 1;
    }
    std::string queryPath = argv[1], treePath = argv[2], dataDir = argv[3];
    using clk = std::chrono::steady_clock;
    auto ms = [](clk::time_point a, clk::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };

    auto t0 = clk::now();
    parseQuery(queryPath);
    buildVars();
    if (treePath == "--tree-from-query") treeFromQuery();
    else parseTree(treePath);
    auto t1 = clk::now();
    validate();
    auto t2 = clk::now();

    if (dataDir == "--validate-only") {
        printf("validate-only: OK (parse %.1f ms, validate %.1f ms)\n",
               ms(t0, t1), ms(t1, t2));
        return 0;
    }

    loadCSVs(dataDir);
    auto t3 = clk::now();
    compute();
    auto t4 = clk::now();

    std::string s = dec(answer);
    printf("COUNT=%s\n", s.c_str());
    if (s.size() > 3)
        printf("digits=%zu (~%c.%se+%zu)\n", s.size(), s[0],
               s.substr(1, 3).c_str(), s.size() - 1);
    printf("root=%s, root rows with nonzero weight: %lld/%d, bignum mults: %lld\n",
           rels[rootId].name.c_str(), rootNonzero, rels[rootId].nrows, nMults);
    printf("timings_ms: parse=%.1f validate=%.1f load=%.1f compute=%.1f total=%.1f\n",
           ms(t0, t1), ms(t1, t2), ms(t2, t3), ms(t3, t4), ms(t0, t4));
    return 0;
}
