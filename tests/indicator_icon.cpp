#include "CalendarIndicatorIcon.h"
#include <algorithm>
#include <stdexcept>

// Native text is rasterized offscreen; no Host, window, or OS permission is used.
int main() {
    const auto style=ii::gui::default_widget_appearance();
    if(calendarDateIconOverlay(0,style) || calendarDateIconOverlay(32,style))throw std::runtime_error("Invalid icon date accepted");
    const auto first=calendarDateIconOverlay(1,style), last=calendarDateIconOverlay(31,style);
    if(!first || !last || (*first)->width()!=5*(*first)->height() || (*first)->rgba().size()!=(*last)->rgba().size() ||
       std::ranges::equal((*first)->rgba(),(*last)->rgba()))throw std::runtime_error("Date overlay was absent, distorted, or unchanged");
    const auto rgba=(*first)->rgba();bool ink=false,transparent=false;
    for(std::size_t i=3;i<rgba.size();i+=4){ink|=rgba[i]!=0;transparent|=rgba[i]==0;}
    if(!ink || !transparent)throw std::runtime_error("Date overlay lost its glyphs or transparency");
    const auto badge=calendarIndicatorBadge("12",style,{.8,.2,.2,1});
    const auto badgeOther=calendarIndicatorBadge("3",style,{.8,.2,.2,1});
    if(!badge || !badgeOther || (*badge)->width()!=(*badge)->height() ||
       std::ranges::equal((*badge)->rgba(),(*badgeOther)->rgba()) || calendarIndicatorBadge("",style,{.8,.2,.2,1}))
        throw std::runtime_error("Badge raster lost its count, shape, or input contract");
}
