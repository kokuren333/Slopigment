// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/desktop/module.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace slopigment::studio::surface {
using Rect = desktop::Rect;
using Id = std::uint32_t; // 0 is reserved for no action
enum class Op { Fill, Outline, Text };
struct Draw {
    Op op{};
    Rect bounds{};
    std::uint32_t rgb{}; // 0xRRGGBB
    std::u8string text{};
};
using List = std::vector<Draw>;
struct Action { Id id{}; Rect bounds{}; bool enabled{true}; };
enum class Event { Down, Up, Move, Cancel, Next, Previous, Activate, Escape };
struct Input { Event kind{}; int x{}, y{}; std::uint32_t pointer{}; };
struct Result { bool consumed{}; Id invoke{}; bool dismissed{}; };

// One modal surface. Owner rebuilds on layout/model changes, cancelling capture.
// Never retains references to the document, platform objects or drawing buffer.
class Overlay {
    std::vector<Action> actions_;
    std::optional<std::uint32_t> pointer_;
    Id focus_{}, previous_{}, pressed_{};
    bool open_{};
    void cancel() { pointer_.reset(); pressed_=0; }
    Id hit(int x,int y) const {
        for(auto i=actions_.rbegin();i!=actions_.rend();++i)
            if(i->bounds.contains(x,y))return i->enabled?i->id:0;
        return 0;
    }
    void step(bool back) {
        auto n=actions_.size();
        std::size_t i=0;
        while(i<n&&actions_[i].id!=focus_)++i;
        if(i==n)i=back?0:n-1;
        for(std::size_t count=0;count<n;++count){
            i=back?(i?i-1:n-1):(i+1)%n;
            if(actions_[i].enabled){focus_=actions_[i].id;return;}
        }
    }
public:
    [[nodiscard]] bool open(std::vector<Action> items,Id restore=0) {
        if(items.empty())return false;
        for(std::size_t i=0;i<items.size();++i){
            if(!items[i].id||!items[i].bounds.visible())return false;
            for(std::size_t j=0;j<i;++j)if(items[i].id==items[j].id)return false;
        }
        if(!open_)previous_=restore;
        actions_.swap(items);open_=true;cancel();focus_=0;step(false);
        return true;
    }
    bool active() const { return open_; }
    Id focus() const { return focus_; }
    void close() { cancel();open_=false;focus_=previous_;actions_.clear(); }
    Result route(Input e) {
        if(!open_)return {};
        Result r{true};
        switch(e.kind){
        case Event::Escape:close();r.dismissed=true;break;
        case Event::Cancel:cancel();break;
        case Event::Down:
            if(!pointer_){pressed_=hit(e.x,e.y);pointer_=e.pointer;if(pressed_)focus_=pressed_;}
            break;
        case Event::Up:
            if(pointer_==e.pointer){if(pressed_==hit(e.x,e.y))r.invoke=pressed_;cancel();}
            break;
        case Event::Previous:case Event::Next:
            if(!pointer_)step(e.kind==Event::Previous);
            break;
        case Event::Activate:if(!pointer_)r.invoke=focus_;break;
        case Event::Move:break;
        }
        return r;
    }
};
}
