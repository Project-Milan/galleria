#include "galleria/dom.hpp"

#include <algorithm>
#include <cctype>

namespace galleria {

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool isContainer(NodeType t) { return t == NodeType::Element || t == NodeType::Document || t == NodeType::Fragment; }

} // namespace

Document::Document() {
    mNodes.emplace_back(); // id 0 is "no node"
    Node doc;
    doc.type = NodeType::Document;
    add(std::move(doc));
    mHtml = createElement("html");
    mHead = createElement("head");
    mBody = createElement("body");
    appendChild(document(), mHtml);
    appendChild(mHtml, mHead);
    appendChild(mHtml, mBody);
    const NodeId root = createElement("div");
    setAttribute(root, "id", "root");
    appendChild(mBody, root);
}

NodeId Document::add(Node n) {
    n.id = static_cast<NodeId>(mNodes.size());
    mNodes.push_back(std::move(n));
    ++mVersion;
    return mNodes.back().id;
}

NodeId Document::createElement(std::string_view tag) {
    Node n;
    n.type = NodeType::Element;
    n.tag = lower(tag);
    return add(std::move(n));
}

NodeId Document::createText(std::string_view text) {
    Node n;
    n.type = NodeType::Text;
    n.text = std::string(text);
    return add(std::move(n));
}

NodeId Document::createComment(std::string_view text) {
    Node n;
    n.type = NodeType::Comment;
    n.text = std::string(text);
    return add(std::move(n));
}

NodeId Document::createFragment() {
    Node n;
    n.type = NodeType::Fragment;
    return add(std::move(n));
}

void Document::detach(NodeId child) {
    if (!valid(child)) return;
    const NodeId parent = mNodes[child].parent;
    if (parent == kNoNode) return;
    std::vector<NodeId>& list = mut(parent).children;
    list.erase(std::remove(list.begin(), list.end(), child), list.end());
    mut(child).parent = kNoNode;
}

bool Document::insertBefore(NodeId parent, NodeId child, NodeId ref) {
    if (!valid(parent) || !valid(child) || !isContainer(mNodes[parent].type)) return false;
    if (contains(child, parent)) return false; // into itself or its own subtree
    if (ref != kNoNode && (!valid(ref) || mNodes[ref].parent != parent)) return false;
    if (child == ref) return true;

    if (mNodes[child].type == NodeType::Fragment) {
        const std::vector<NodeId> moving = mNodes[child].children;
        for (const NodeId c : moving)
            if (!insertBefore(parent, c, ref)) return false;
        return true;
    }
    detach(child);
    std::vector<NodeId>& list = mut(parent).children;
    auto at = ref == kNoNode ? list.end() : std::find(list.begin(), list.end(), ref);
    list.insert(at, child);
    mut(child).parent = parent;
    return true;
}

bool Document::removeChild(NodeId parent, NodeId child) {
    if (!valid(parent) || !valid(child) || mNodes[child].parent != parent) return false;
    detach(child);
    return true;
}

void Document::setTextContent(NodeId id, std::string_view text) {
    if (!valid(id)) return;
    if (mNodes[id].type == NodeType::Text || mNodes[id].type == NodeType::Comment) {
        setData(id, text);
        return;
    }
    const std::vector<NodeId> old = mNodes[id].children;
    for (const NodeId c : old) detach(c);
    if (!text.empty()) appendChild(id, createText(text));
}

std::string Document::textContent(NodeId id) const {
    if (!valid(id)) return {};
    const Node& n = mNodes[id];
    if (n.type == NodeType::Text) return n.text;
    if (n.type == NodeType::Comment) return {};
    std::string out;
    for (const NodeId c : n.children) out += textContent(c);
    return out;
}

void Document::setData(NodeId id, std::string_view text) {
    if (!valid(id)) return;
    mut(id).text = std::string(text);
}

void Document::setValue(NodeId id, std::string_view value) {
    if (!valid(id) || (mNodes[id].hasValue && mNodes[id].value == value)) return;
    Node& n = mut(id);
    n.value = std::string(value);
    n.hasValue = true;
}

std::string Document::value(NodeId id) const {
    if (!valid(id)) return {};
    if (mNodes[id].hasValue) return mNodes[id].value;
    const auto v = attribute(id, "value");
    return v ? std::string(*v) : std::string();
}

void Document::setAttribute(NodeId id, std::string_view name, std::string_view value) {
    if (!valid(id) || mNodes[id].type != NodeType::Element) return;
    const std::string key = lower(name);
    auto& attrs = mut(id).attributes;
    for (auto& [k, v] : attrs) {
        if (k == key) {
            v = std::string(value);
            return;
        }
    }
    attrs.emplace_back(key, std::string(value));
}

void Document::removeAttribute(NodeId id, std::string_view name) {
    if (!valid(id)) return;
    const std::string key = lower(name);
    auto& attrs = mut(id).attributes;
    attrs.erase(std::remove_if(attrs.begin(), attrs.end(), [&](const auto& a) { return a.first == key; }), attrs.end());
}

std::optional<std::string_view> Document::attribute(NodeId id, std::string_view name) const {
    if (!valid(id)) return std::nullopt;
    for (const auto& [k, v] : mNodes[id].attributes)
        if (k == name) return std::string_view(v);
    return std::nullopt;
}

void Document::setStyle(NodeId id, std::string_view property, std::string_view value) {
    if (!valid(id) || mNodes[id].type != NodeType::Element) return;
    auto& style = mut(id).style;
    auto it = std::find_if(style.begin(), style.end(), [&](const auto& p) { return p.first == property; });
    if (value.empty()) {
        if (it != style.end()) style.erase(it);
    } else if (it != style.end()) {
        it->second = std::string(value);
    } else {
        style.emplace_back(std::string(property), std::string(value));
    }
}

std::optional<std::string_view> Document::style(NodeId id, std::string_view property) const {
    if (!valid(id)) return std::nullopt;
    for (const auto& [k, v] : mNodes[id].style)
        if (k == property) return std::string_view(v);
    return std::nullopt;
}

bool Document::contains(NodeId ancestor, NodeId node) const {
    for (NodeId n = node; valid(n); n = mNodes[n].parent)
        if (n == ancestor) return true;
    return false;
}

NodeId Document::elementById(std::string_view id, NodeId root) const {
    if (!valid(root)) return kNoNode;
    for (const NodeId c : mNodes[root].children) {
        const Node& n = mNodes[c];
        if (n.type == NodeType::Element) {
            const auto v = attribute(c, "id");
            if (v && *v == id) return c;
        }
        if (const NodeId found = elementById(id, c)) return found;
    }
    return kNoNode;
}

} // namespace galleria
