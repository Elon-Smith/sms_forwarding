#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>
// @state@
std::array<ForwardCompletion,8>s_forward_completions;
uint32_t s_next_completion_id=0;int s_mutex=1;
constexpr int portMAX_DELAY=0,pdTRUE=1;
void ensure_init(){}int xSemaphoreTake(int,int){return pdTRUE;}void xSemaphoreGive(int){}
std::vector<uint32_t> marked;void idf_inbox_mark_forwarded(uint32_t id){marked.push_back(id);}
// @functions@
int main(){
    assert(register_forward_completion_locked(0,1)==0&&register_forward_completion_locked(1,0)==0);
    auto a=register_forward_completion_locked(11,3),b=register_forward_completion_locked(22,1);
    note_forward_target_success(a);assert(marked.empty());note_forward_target_success(b);assert(marked==std::vector<uint32_t>{22});
    note_forward_target_success(a);assert(marked.size()==1);note_forward_target_success(a);assert((marked==std::vector<uint32_t>{22,11}));
    note_forward_target_success(a);note_forward_target_success(0);assert(marked.size()==2);
    auto c=register_forward_completion_locked(33,2);note_forward_target_success(c);cancel_forward_completion(c);note_forward_target_success(c);assert(marked.size()==2);
    s_next_completion_id=UINT32_MAX;assert(register_forward_completion_locked(44,1)==1);
    for(int i=0;i<7;++i)assert(register_forward_completion_locked(50+i,1)!=0);
    assert(register_forward_completion_locked(99,1)==0);cancel_forward_completion_locked(1);assert(register_forward_completion_locked(99,1)!=0);
    puts("forward completion: all targets required, independent inbox IDs, failed target cancellation, full table and counter wrap passed");
}
