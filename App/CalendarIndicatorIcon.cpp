#include "CalendarIndicatorIcon.h"
#include <iiGUI/Text.h>
#include <algorithm>
#include <cmath>
#include <utility>

// The existing artwork's red header occupies the upper fifth. Text is shaped
// by iiGUI using the supplied LVUI title role and a matching 5:1 overlay.
ii::core::Result<std::shared_ptr<const ii::gui::RasterImage>> calendarDateIconOverlay(unsigned day, const ii::gui::WidgetAppearance& appearance) {
    if(day<1 || day>31)return ii::core::fail(ii::core::ErrorCode::invalid_argument,"Invalid calendar icon day");
    const auto fallback=ii::gui::default_text_tokens().front();
    const auto role=appearance.text_styles ? appearance.text_styles->front() : ii::gui::TextRoleStyle{double(fallback.pixels),double(fallback.pixels),unsigned(fallback.weight)};
    const auto ink=appearance.text_colors ? appearance.text_colors->front() : ii::gui::WidgetColor{1,1,1,appearance.text_alpha.front()};
    ii::gui::TextRun text;
    text.bounds={0,0,static_cast<float>(role.line_height*5),static_cast<float>(role.line_height)};
    text.text=std::to_string(day);text.color={static_cast<float>(ink.red),static_cast<float>(ink.green),static_cast<float>(ink.blue),static_cast<float>(ink.alpha)};
    text.font_family=appearance.font_family;text.font_size=static_cast<float>(role.font_size);text.font_weight=role.font_weight;
    text.line_height=static_cast<float>(role.line_height);text.alignment=ii::gui::TextAlignment::center;
    auto bitmap=ii::gui::render_text(std::move(text),4);
    if(!bitmap)return std::unexpected(bitmap.error());
    return ii::gui::rgba_image(bitmap->width,bitmap->height,std::move(bitmap->rgba));
}

ii::core::Result<std::shared_ptr<const ii::gui::RasterImage>> calendarIndicatorBadge(
    std::string_view count, const ii::gui::WidgetAppearance& appearance, ii::gui::WidgetColor accent) {
    if(count.empty() || count.size()>4 ||
       !std::ranges::all_of(count,[](unsigned char c){return (c>='0' && c<='9') || c=='+';}) ||
       (count.find('+')!=std::string_view::npos && (count.size()==1 || count.find('+')!=count.size()-1)))
        return ii::core::fail(ii::core::ErrorCode::invalid_argument,"Invalid indicator badge count");
    const auto fallback=ii::gui::default_text_tokens().front();
    const auto role=appearance.text_styles ? appearance.text_styles->front() : ii::gui::TextRoleStyle{double(fallback.pixels),double(fallback.pixels),unsigned(fallback.weight)};
    if(!std::isfinite(role.line_height) || !std::isfinite(role.font_size) || role.line_height<=0 || role.line_height>256 || role.font_size<=0 || role.font_size>256 ||
       !std::isfinite(accent.red) || !std::isfinite(accent.green) || !std::isfinite(accent.blue) || !std::isfinite(accent.alpha))
        return ii::core::fail(ii::core::ErrorCode::invalid_argument,"Invalid indicator badge typography");
    const auto ink=appearance.text_colors ? appearance.text_colors->front() : ii::gui::WidgetColor{1,1,1,appearance.text_alpha.front()};
    const auto dimension=role.line_height*2;
    ii::gui::TextRun text;text.bounds={0,0,static_cast<float>(dimension),static_cast<float>(role.line_height)};
    text.text=std::string(count);text.color={float(ink.red),float(ink.green),float(ink.blue),float(ink.alpha)};
    text.font_family=appearance.font_family;text.font_size=float(role.font_size*std::min(1.0,2.3/double(count.size())));
    text.font_weight=role.font_weight;text.line_height=float(role.line_height);text.alignment=ii::gui::TextAlignment::center;
    auto glyphs=ii::gui::render_text(std::move(text),4);if(!glyphs)return std::unexpected(glyphs.error());
    const auto size=glyphs->width;if(!size || glyphs->height>size)return ii::core::fail(ii::core::ErrorCode::failed,"Cannot size indicator badge");
    std::vector<std::uint8_t> pixels(std::size_t(size)*size*4,0);
    const auto channel=[](double value){return unsigned(std::lround(std::clamp(value,0.0,1.0)*255));};
    const unsigned background[]{channel(accent.red),channel(accent.green),channel(accent.blue)};
    const auto radius=double(size)/2;const auto vertical=(size-glyphs->height)/2;
    for(unsigned y=0;y<size;++y)for(unsigned x=0;x<size;++x){
        const auto position=(std::size_t(y)*size+x)*4;
        const auto dx=double(x)+.5-radius,dy=double(y)+.5-radius;
        const auto coverage=std::clamp(radius-std::sqrt(dx*dx+dy*dy)+.5,0.0,1.0);
        const auto alpha=unsigned(std::lround(255*coverage*std::clamp(accent.alpha,0.0,1.0)));
        unsigned textAlpha=0;std::size_t glyph=0;
        if(y>=vertical && y<vertical+glyphs->height){glyph=(std::size_t(y-vertical)*size+x)*4;textAlpha=glyphs->rgba[glyph+3];}
        for(unsigned c=0;c<3;++c){
            const auto foreground=textAlpha?unsigned(glyphs->rgba[glyph+c]):0;
            pixels[position+c]=std::uint8_t((foreground*textAlpha+background[c]*(255-textAlpha)+127)/255);
        }
        pixels[position+3]=std::uint8_t(alpha);
    }
    return ii::gui::rgba_image(size,size,std::move(pixels));
}
