// SPDX-License-Identifier: Apache-2.0
#include "svg.hpp"
#include "study.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
namespace fs=std::filesystem;
namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace workbench;

std::string snapshot(bool large) {
    const desktop::Viewport viewport=large ? desktop::Viewport{2880,1822,192} : desktop::Viewport{1080,710,96};
    Session s(17,1920,1080,{viewport});
    Services services;
    if (large) services.title=u8"風のかたち";
    Workspace ui(s,services);
    if (large) regression::study(s,ui);
    const auto& l=ui.layout();
    const auto frame=ui.paint(true);
    std::cout<<l.client.width<<"x"<<l.client.height<<" dpi="<<l.dpi<<" view="<<l.view.width<<"x"<<l.view.height
             <<" paper="<<l.paper.width<<"x"<<l.paper.height<<" visible="<<l.visible.width<<"x"<<l.visible.height
             <<" map="<<l.map.width<<"x"<<l.map.height<<" window="<<l.window.width<<"x"<<l.window.height
             <<" items="<<ui.items().size()<<" draws="<<frame.background.size()<<"+"<<frame.images.size()
             <<"+"<<frame.foreground.size()<<'\n';
    return regression::Svg{}.render(frame,l.client);
}
} // namespace

int main(int argc,char** argv) {
    try {
        CHECK(argc==3);
        const auto mode=std::string_view(argv[1]);
        CHECK(mode=="--check" || mode=="--write");
        const fs::path folder=argv[2];
        for (bool large:{false,true}) {
            const auto data=snapshot(large);
            const auto file=folder/(large?"workbench-2880x1822.svg":"workbench-1080x710.svg");
            if (mode=="--write") {
                std::ofstream out(file,std::ios::binary);
                out<<data;
                out.close();
                CHECK(out);
            } else {
                std::ifstream input(file,std::ios::binary);
                CHECK(input);
                const std::string expected{std::istreambuf_iterator<char>(input),{}};
                CHECK(data==expected);
            }
        }
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
