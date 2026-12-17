// The web UI's document tree. Nodes are addressed by id (an index into the document, never reused
// while the document lives), which is how the script side refers to them; the tree, attributes and
// inline styles live here so the style, layout and paint stages read plain C++ data.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace galleria {

using NodeId = uint32_t;
inline constexpr NodeId kNoNode = 0;

enum class NodeType : uint8_t {
    Element = 1,
    Text = 3,
    Comment = 8,
    Document = 9,
    Fragment = 11,
};

struct Node {
    NodeId id = kNoNode;
    NodeType type = NodeType::Element;
    std::string tag; // elements: lower-case tag name
    NodeId parent = kNoNode;
    std::vector<NodeId> children;
    std::vector<std::pair<std::string, std::string>> attributes; // in insertion order
    std::vector<std::pair<std::string, std::string>> style;      // inline style: property (kebab-case) → value
    std::string text;                                            // Text / Comment data
    // A text field's (<input>, <textarea>) current value, once set (until then its value attribute).
    std::string value;
    bool hasValue = false;
};

class Document {
public:
    Document();

    // The document node, <html>, <head>, <body>, and <div id="root"> (the page shells' only content).
    NodeId document() const { return 1; }
    NodeId html() const { return mHtml; }
    NodeId head() const { return mHead; }
    NodeId body() const { return mBody; }

    NodeId createElement(std::string_view tag);
    NodeId createText(std::string_view text);
    NodeId createComment(std::string_view text);
    NodeId createFragment();

    bool valid(NodeId id) const { return id != kNoNode && id < mNodes.size(); }
    const Node& node(NodeId id) const { return mNodes[id]; }
    size_t nodeCount() const { return mNodes.size() - 1; }

    // Inserts `child` before `ref` (kNoNode = at the end), first detaching it from its parent. A
    // fragment's children move instead of the fragment. False when the move would be invalid (a node
    // into itself or its own subtree, or into a non-container).
    bool insertBefore(NodeId parent, NodeId child, NodeId ref);
    bool appendChild(NodeId parent, NodeId child) { return insertBefore(parent, child, kNoNode); }
    bool removeChild(NodeId parent, NodeId child);
    void detach(NodeId child);
    // Replaces every child with one text node (none for empty text): textContent / innerHTML of a <style>.
    void setTextContent(NodeId id, std::string_view text);
    std::string textContent(NodeId id) const;
    void setData(NodeId id, std::string_view text); // Text / Comment
    // A text field's value (what input.value reads; laid out as the field's text).
    void setValue(NodeId id, std::string_view value);
    std::string value(NodeId id) const;

    void setAttribute(NodeId id, std::string_view name, std::string_view value);
    void removeAttribute(NodeId id, std::string_view name);
    std::optional<std::string_view> attribute(NodeId id, std::string_view name) const;

    // Inline style: an empty value removes the property.
    void setStyle(NodeId id, std::string_view property, std::string_view value);
    std::optional<std::string_view> style(NodeId id, std::string_view property) const;

    bool contains(NodeId ancestor, NodeId node) const; // inclusive
    bool connected(NodeId id) const { return contains(document(), id); }
    // First element in tree order under `root` (exclusive) with this id attribute.
    NodeId elementById(std::string_view id, NodeId root = 1) const;

    // Bumped on every change: the style and layout stages compare it to skip unchanged frames.
    uint64_t version() const { return mVersion; }

private:
    NodeId add(Node n);
    Node& mut(NodeId id) {
        ++mVersion;
        return mNodes[id];
    }

    std::vector<Node> mNodes;
    NodeId mHtml = kNoNode, mHead = kNoNode, mBody = kNoNode;
    uint64_t mVersion = 0;
};

} // namespace galleria
