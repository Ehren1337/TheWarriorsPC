#pragma once
// Exclusive arena ownership only. The caller has reset the destination command
// list and discarded its slices;source/destination GPU fences must be complete.
// No wait,allocation,capacity tuning,buffer copy or new cache is performed here.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

namespace temp_recomp {
template<class Frame>uint64_t UploadOwnerCapacity(const Frame&frame){
    if constexpr(requires{frame.upload_pages;})return frame.capacity+frame.upload_pages.Bytes();
    else return frame.capacity;
}
template<class Frame>
bool MoveCompletedUploadOwner(Frame& destination,Frame& source,uint64_t completed,bool fresh_list){
    if(!fresh_list||&destination==&source||completed==std::numeric_limits<uint64_t>::max()||
       destination.used||destination.fence>completed||source.fence>completed||
       !source.upload||!source.map||!source.capacity||source.used>source.capacity)return false;
    if(destination.upload&&(!destination.map||!destination.capacity||
       destination.upload.Get()==source.upload.Get()))return false;
    if constexpr(requires{destination.upload_pages;})if(destination.upload_pages.Used()||(destination.upload&&source.capacity<destination.capacity))return false;
    // A borrowed subrange stays attached to its original frame until
    // the renderer releases the lender bound at completed reset.
    if constexpr (requires { source.upload_pages.HasBorrowedPage(); })
        if (source.upload_pages.HasBorrowedPage()) return false;
    const auto source_capacity=UploadOwnerCapacity(source),destination_capacity=UploadOwnerCapacity(destination);
    const auto source_size=std::max(source_capacity,source.grow_to);
    const auto destination_size=std::max(destination_capacity,destination.grow_to);
    if(destination.upload&&(source_size<destination_size||
       (source_size==destination_size&&(source_capacity<destination_capacity||
        (source_capacity==destination_capacity&&source.fence<=destination.fence)))))return false;
    const auto required=destination.grow_to;
    if constexpr(requires{destination.upload_pages;}){
        if(!source.upload_pages.Reset(completed,source.fence,true))return false;
        destination.upload_pages=std::move(source.upload_pages);
    }
    destination.upload=std::move(source.upload);
    destination.map=std::exchange(source.map,nullptr);
    destination.capacity=std::exchange(source.capacity,0);
    destination.grow_to=std::max(required,std::exchange(source.grow_to,0));
    destination.upload_gpu=std::exchange(source.upload_gpu,0);
    source.used=0;
    return true;
}

template<class Frame,size_t Count>
bool ReuseCompletedUploadOwner(Frame& destination,Frame(&frames)[Count],uint64_t completed,bool fresh_list,size_t minimum_owners=1){
    if(!fresh_list||destination.used||destination.fence>completed||completed==std::numeric_limits<uint64_t>::max())return false;
    if constexpr(requires{destination.upload_pages;})if(destination.upload_pages.Used())return false;
    if(minimum_owners<1||minimum_owners>Count)return false;
    size_t owners=0;for(const auto&frame:frames)owners+=bool(frame.upload);
    if(destination.upload&&owners<=minimum_owners)return false;
    Frame*best=&destination;
    for(auto&frame:frames){
        if(&frame==&destination||!frame.upload||!frame.map||!frame.capacity||
           frame.used>frame.capacity||frame.fence>completed)continue;
        if constexpr(requires{destination.upload_pages;})if(destination.upload&&frame.capacity<destination.capacity)continue;
        if constexpr (requires { frame.upload_pages.HasBorrowedPage(); })
            if (frame.upload_pages.HasBorrowedPage()) continue;
        const auto capacity=UploadOwnerCapacity(frame),best_capacity=UploadOwnerCapacity(*best);
        const auto desired=std::max(capacity,frame.grow_to);
        const auto previous=std::max(best_capacity,best->grow_to);
        // Consolidating populated slots requires newer completed work. Fill a
        // vacant slot from the oldest ready equal arena,so retained owners
        // alternate instead of leaving one idle. Capacity is never reduced.
        if(!best->upload||desired>previous||(desired==previous&&
           (capacity>best_capacity||
            (capacity==best_capacity&&(destination.upload?frame.fence>best->fence:frame.fence<best->fence)))))best=&frame;
    }
    return best!=&destination&&MoveCompletedUploadOwner(destination,*best,completed,true);
}
}
