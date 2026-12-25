// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

#include "video_core/grrport/grr/title_comic.h"

namespace GrrPort::Grr::TitleComic {

namespace {

enum Type : u32 {
    Node = 0,
    Draw = 2,
    TextBox = 3,
    Material = 4,
    Names = 6,
    Textures = 7,
    Animation = 9,
    TypeCount = 12,
};

// Fields, in words. Each chunk but the names and the textures starts with its size, its header's
// size and its place among its kind.
constexpr size_t Size = 0;
constexpr size_t Id = 2;

constexpr size_t NodeParent = 4;
// The hash of its name, by which animations find it, and its place in the node above it.
constexpr size_t NodeHash = 5;
constexpr size_t NodeX = 6;
constexpr size_t NodeY = 7;
constexpr size_t NodeChildren = 16;
// Pairs of a type and a place, then the extensions.
constexpr size_t NodeChild = 17;
// {1, 1, "button", the button's name, 2} makes a node without children the place of a button.
constexpr size_t NodeButton = 20;
constexpr size_t ButtonNodeWords = 22;
// {3, count, count of {four hashes, a place, what the place is of}}.
constexpr u32 TracksExtension = 3;
constexpr size_t TrackWords = 6;
constexpr u32 TrackOfMaterial = 1;
constexpr u32 TrackOfNode = 13;

constexpr size_t DrawNode = 4;
constexpr size_t DrawParts = 8;
constexpr size_t DrawMaterial = 9;

constexpr size_t BoxNode = 4;
constexpr size_t BoxMaterial = 5;
constexpr size_t BoxWidth = 6;
constexpr size_t BoxHeight = 7;

constexpr size_t MaterialKind = 4;
constexpr size_t MaterialName = 5;
constexpr u32 TextMaterial = 1;

constexpr size_t AnimationNode = 4;
constexpr size_t AnimationClips = 7;
constexpr size_t AnimationClip = 8;
constexpr size_t ClipWords = 5;

using Words = std::vector<u32>;
using Places = std::map<u32, u32>;

class Builder {
public:
    Builder(std::span<const Chunk> table_, const ReadFile& read) : table(table_) {
        // The chunks before the textures and those after them, each in one read.
        std::array<std::pair<u32, u32>, 2> ranges{{{~0U, 0}, {~0U, 0}}};
        size_t range = 0;
        for (const Chunk& chunk : table) {
            if (chunk.type == Textures) {
                range = 1;
                continue;
            }
            if (chunk.type >= TypeCount || chunk.size > MaxRead || chunk.offset > MaxOffset) {
                return;
            }
            auto& [begin, end] = ranges[range];
            begin = std::min(begin, chunk.offset);
            end = std::max(end, chunk.offset + chunk.size);
        }
        std::array<std::vector<u8>, 2> bytes;
        for (size_t i = 0; i < ranges.size(); i++) {
            const auto [begin, end] = ranges[i];
            if (begin >= end || end - begin > MaxRead) {
                return;
            }
            bytes[i].resize(end - begin);
            read(bytes[i].data(), begin, end - begin);
        }
        range = 0;
        for (u32 i = 0; i < table.size(); i++) {
            const Chunk& chunk = table[i];
            places[std::min<u32>(chunk.type, TypeCount - 1)].push_back(i);
            if (chunk.type == Textures) {
                range = 1;
                chunks.emplace_back();
                continue;
            }
            Words& words = chunks.emplace_back(chunk.size / sizeof(u32));
            const u8* const from = bytes[range].data() + chunk.offset - ranges[range].first;
            if (chunk.type == Names) {
                names.assign(reinterpret_cast<const char*>(from), chunk.size);
                continue;
            }
            if (chunk.size % sizeof(u32) != 0) {
                return;
            }
            std::memcpy(words.data(), from, chunk.size);
            if (words.size() < 8 || words[Size] != chunk.size) {
                return;
            }
        }
        if (places[Names].size() != 1 || places[Textures].size() != 1) {
            return;
        }
        valid = !names.empty() && names.back() == '\0';
    }

    std::optional<Comic> Build(const char* text_key, float text_scale) {
        if (!valid) {
            return std::nullopt;
        }
        const std::optional<Button> credits = Find("title_credits");
        const std::optional<Button> gallery = Find("titlebtn_gallery");
        if (!credits || !gallery || credits->parent != gallery->parent ||
            !HasChildren(Get(Node, credits->parent)) || !Collect(credits->root) ||
            !CollectMaterials() || !CollectAnimations()) {
            return std::nullopt;
        }
        const size_t added =
            nodes.size() + draws.size() + boxes.size() + materials.size() + animations.size();
        if (added != ExitChunks) {
            return std::nullopt;
        }

        // The copies are made before the originals move.
        std::vector<std::pair<u32, Words>> copies;
        const auto add = [&](u32 type, u32 place, const Places& moved) -> Words& {
            Words& words = copies.emplace_back(type, Get(type, place)).second;
            words[Id] = moved.at(place);
            return words;
        };
        for (const auto [place, to] : nodes) {
            Words& words = add(Node, place, nodes);
            if (const auto parent = nodes.find(words[NodeParent]); parent != nodes.end()) {
                words[NodeParent] = parent->second;
            }
            if (!Renumber(words)) {
                return std::nullopt;
            }
        }
        for (const auto [place, to] : draws) {
            Words& words = add(Draw, place, draws);
            words[DrawNode] = nodes.at(words[DrawNode]);
            if (const auto material = materials.find(words[DrawMaterial]);
                material != materials.end()) {
                words[DrawMaterial] = material->second;
            }
        }
        for (const auto [place, to] : boxes) {
            Words& words = add(TextBox, place, boxes);
            if (words[BoxMaterial] == credits->text) {
                Scale(words[BoxWidth], text_scale);
                Scale(words[BoxHeight], text_scale);
            }
            words[BoxNode] = nodes.at(words[BoxNode]);
            words[BoxMaterial] = materials.at(words[BoxMaterial]);
        }
        for (const auto [place, to] : materials) {
            Words& words = add(Material, place, materials);
            if (words[MaterialKind] == TextMaterial) {
                words[MaterialName] =
                    AddName(place == credits->text ? text_key : "exposed_button05");
            }
        }
        for (const auto [place, to] : animations) {
            Words& words = add(Animation, place, animations);
            words[AnimationNode] = nodes.at(words[AnimationNode]);
            for (u32 i = 0; i < words[AnimationClips]; i++) {
                u32& name = words[AnimationClip + i * ClipWords];
                std::string copy{Name(name)};
                Rename(copy, "btn02cv", "btn05ex");
                Rename(copy, "free", "exit");
                if (copy == Name(name)) {
                    return std::nullopt;
                }
                name = AddName(copy);
            }
        }

        const float credits_y = Y(credits->root);
        const float gallery_y = Y(gallery->root);
        SetY(gallery->root, gallery_y + (gallery_y - credits_y));
        SetY(credits->root, gallery_y);
        AddChild(credits->parent, nodes.at(credits->root));

        Comic comic{.table{table.begin(), table.end()}, .data{}};
        for (const u32 place : {gallery->root, credits->root, credits->parent}) {
            Store(comic, comic.table[places[Node][place]], Get(Node, place));
        }
        StoreNames(comic);
        // A chunk's place among its kind is the order it has in the table.
        std::ranges::sort(copies, {}, [](const std::pair<u32, Words>& copy) {
            return std::pair{copy.first, copy.second[Id]};
        });
        for (const auto& [type, words] : copies) {
            comic.table.push_back({.type = type, .offset = 0, .size = 0, .zero = 0});
            Store(comic, comic.table.back(), words);
        }
        return comic;
    }

    std::optional<Comic> BuildMap(const char* name) {
        if (!valid) {
            return std::nullopt;
        }
        u32 like = 0;
        while (like < places[Node].size() &&
               (Get(Node, like).size() != ButtonNodeWords || Get(Node, like)[NodeChildren] != 0 ||
                Name(Get(Node, like)[NodeButton]) != "pause2option")) {
            like++;
        }
        if (!Has(Node, like) || !Has(Node, Get(Node, like)[NodeParent]) ||
            !HasChildren(Get(Node, Get(Node, like)[NodeParent]))) {
            return std::nullopt;
        }
        const u32 place = static_cast<u32>(places[Node].size());
        Words node = Get(Node, like);
        node[Id] = place;
        // No animation moves it from its place, as they do the others.
        node[NodeHash] = ~node[NodeHash];
        node[NodeX] = std::bit_cast<u32>(MapX);
        node[NodeY] = std::bit_cast<u32>(MapY);
        node[NodeButton] = AddName(name);
        AddChild(node[NodeParent], place);

        Comic comic{.table{table.begin(), table.end()}, .data{}};
        Store(comic, comic.table[places[Node][node[NodeParent]]], Get(Node, node[NodeParent]));
        StoreNames(comic);
        comic.table.push_back({.type = Node, .offset = 0, .size = 0, .zero = 0});
        Store(comic, comic.table.back(), node);
        return comic;
    }

private:
    // Clear of the bubbles beside it, both where Return to Game stands in a mission and where it
    // stands without Cancel Mission. A bubble is 2.9 wide and 0.6 high, and the row is at -0.36.
    static constexpr float MapX = 0.1f;
    static constexpr float MapY = -0.26f;
    static constexpr u32 MaxRead = 1024 * 1024;
    static constexpr u32 MaxOffset = 0x40000000;

    // A button's root is the grandparent of the node with its box, whose text says which it is.
    struct Button {
        u32 text;
        u32 root;
        u32 parent;
    };

    Words& Get(u32 type, u32 place) {
        return chunks[places[type][place]];
    }

    bool Has(u32 type, u32 place) const {
        return place < places[type].size();
    }

    std::string_view Name(u32 offset) const {
        return offset < names.size() ? std::string_view{names.data() + offset} : "";
    }

    u32 AddName(std::string_view name) {
        const u32 offset = static_cast<u32>(names.size());
        names.append(name);
        names.push_back('\0');
        return offset;
    }

    static void Rename(std::string& name, std::string_view from, std::string_view to) {
        if (const size_t at = name.find(from); at != std::string::npos) {
            name.replace(at, from.size(), to);
        }
    }

    static void Scale(u32& word, float scale) {
        float value;
        std::memcpy(&value, &word, sizeof(value));
        value *= scale;
        std::memcpy(&word, &value, sizeof(value));
    }

    float Y(u32 node) {
        float y;
        std::memcpy(&y, &Get(Node, node)[NodeY], sizeof(y));
        return y;
    }

    void SetY(u32 node, float y) {
        std::memcpy(&Get(Node, node)[NodeY], &y, sizeof(y));
    }

    static void Store(Comic& comic, Chunk& chunk, const Words& words) {
        chunk.offset = DataOffset + static_cast<u32>(comic.data.size());
        chunk.size = static_cast<u32>(words.size() * sizeof(u32));
        const u8* const bytes = reinterpret_cast<const u8*>(words.data());
        comic.data.insert(comic.data.end(), bytes, bytes + chunk.size);
    }

    void StoreNames(Comic& comic) {
        names.resize((names.size() + 3) / 4 * 4);
        Words words(names.size() / sizeof(u32));
        std::memcpy(words.data(), names.data(), names.size());
        Store(comic, comic.table[places[Names][0]], words);
    }

    void AddChild(u32 node, u32 place) {
        Words& words = Get(Node, node);
        const std::array child{u32{Node}, place};
        words.insert(words.begin() + NodeChild + 2 * words[NodeChildren], child.begin(),
                     child.end());
        words[NodeChildren]++;
        words[Size] += sizeof(child);
    }

    std::optional<Button> Find(std::string_view text) {
        for (u32 i = 0; i < places[TextBox].size(); i++) {
            const u32 material = Get(TextBox, i)[BoxMaterial];
            if (!Has(Material, material) || Name(Get(Material, material)[MaterialName]) != text) {
                continue;
            }
            // The text's node, the box's, the one that slides, the root, and what holds them all.
            u32 node = Get(TextBox, i)[BoxNode];
            std::array<u32, 5> path{};
            for (u32& step : path) {
                if (!Has(Node, node) || Get(Node, node).size() <= NodeChild) {
                    return std::nullopt;
                }
                step = node;
                node = Get(Node, node)[NodeParent];
            }
            return Button{.text = material, .root = path[3], .parent = path[4]};
        }
        return std::nullopt;
    }

    static bool HasChildren(const Words& node) {
        return node.size() >= NodeChild && node[NodeChildren] <= (node.size() - NodeChild) / 2;
    }

    bool Collect(u32 node) {
        if (!Has(Node, node) || nodes.contains(node)) {
            return false;
        }
        Next(nodes, Node, node);
        const Words& words = Get(Node, node);
        if (!HasChildren(words)) {
            return false;
        }
        for (u32 i = 0; i < words[NodeChildren]; i++) {
            const u32 type = words[NodeChild + 2 * i];
            const u32 place = words[NodeChild + 2 * i + 1];
            if (type == Node) {
                if (!Collect(place)) {
                    return false;
                }
            } else if ((type == Draw || type == TextBox) && Has(type, place)) {
                Next(type == Draw ? draws : boxes, type, place);
            } else {
                return false;
            }
        }
        return true;
    }

    // The materials only this button uses: its texts' share one that shows nothing.
    bool CollectMaterials() {
        for (const auto [place, to] : draws) {
            const Words& words = Get(Draw, place);
            if (words.size() <= DrawMaterial || words[DrawParts] != 1 ||
                !Has(Material, words[DrawMaterial])) {
                return false;
            }
            const u32 material = words[DrawMaterial];
            bool shared = false;
            for (u32 i = 0; i < places[Draw].size(); i++) {
                shared |= !draws.contains(i) && Get(Draw, i).size() > DrawMaterial &&
                          Get(Draw, i)[DrawMaterial] == material;
            }
            if (!shared) {
                Next(materials, Material, material);
            }
        }
        for (const auto [place, to] : boxes) {
            const u32 material = Get(TextBox, place)[BoxMaterial];
            if (!Has(Material, material)) {
                return false;
            }
            Next(materials, Material, material);
        }
        return true;
    }

    bool CollectAnimations() {
        for (u32 i = 0; i < places[Animation].size(); i++) {
            const Words& words = Get(Animation, i);
            if (words.size() < AnimationClip ||
                words[AnimationClips] > (words.size() - AnimationClip) / ClipWords) {
                return false;
            }
            if (nodes.contains(words[AnimationNode])) {
                Next(animations, Animation, i);
            }
        }
        return true;
    }

    // Gives a chunk's copy the next place of its kind.
    void Next(Places& moved, u32 type, u32 place) {
        const u32 to = static_cast<u32>(places[type].size() + moved.size());
        moved.try_emplace(place, to);
    }

    // Points a node's children and extensions at the copies.
    bool Renumber(Words& words) const {
        size_t at = NodeChild;
        for (u32 i = 0; i < words[NodeChildren]; i++, at += 2) {
            const Places& moved = words[at] == Node ? nodes : (words[at] == Draw ? draws : boxes);
            words[at + 1] = moved.at(words[at + 1]);
        }
        while (at < words.size()) {
            if (words[at] != TracksExtension || at + 2 > words.size() ||
                words[at + 1] > (words.size() - at - 2) / TrackWords) {
                return false;
            }
            const u32 count = words[at + 1];
            at += 2;
            for (u32 i = 0; i < count; i++, at += TrackWords) {
                const u32 kind = words[at + 5];
                const Places& moved = kind == TrackOfNode ? nodes : materials;
                const auto to = moved.find(words[at + 4]);
                if ((kind != TrackOfNode && kind != TrackOfMaterial) || to == moved.end()) {
                    return false;
                }
                words[at + 4] = to->second;
            }
        }
        return true;
    }

    std::span<const Chunk> table;
    // The table's chunks by type, and each chunk's words.
    std::array<std::vector<u32>, TypeCount> places;
    std::vector<Words> chunks;
    std::string names;
    bool valid = false;
    // The button's chunks and the places of their copies.
    Places nodes;
    Places draws;
    Places boxes;
    Places materials;
    Places animations;
};

} // namespace

std::optional<Comic> AddExit(std::span<const Chunk> table, const ReadFile& read,
                             const char* text_key, float text_scale) {
    try {
        return Builder{table, read}.Build(text_key, text_scale);
    } catch (const std::out_of_range&) {
        // A chunk of the button belongs to a node outside it.
        return std::nullopt;
    }
}

std::optional<Comic> AddMap(std::span<const Chunk> table, const ReadFile& read, const char* name) {
    return Builder{table, read}.BuildMap(name);
}

} // namespace GrrPort::Grr::TitleComic
