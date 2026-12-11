#include <cassert>
#include <cstdio>
#include <string>
#include <vector>
#include "idf_esim_codec.h"
using namespace idf_esim_internal;
int main(){
    const uint8_t tag[]={0x5a};std::string message;Tlv parsed;
    for(size_t n:{0U,1U,127U,128U,255U,256U,1024U}){
        std::vector<uint8_t> payload(n,0x12),encoded;append_tlv(encoded,tag,payload);
        assert(parse_tlv(encoded,parsed,message)&&parsed.value==payload&&tag_is(parsed,tag));
        size_t pos=0;TlvSpan span;assert(parse_tlv_span(encoded,encoded.size(),pos,span,message));assert(span.valueLength==n&&pos==encoded.size());
        if(!payload.empty()){encoded.pop_back();assert(!parse_tlv(encoded,parsed,message));}
    }
    for(const auto& data:std::vector<std::vector<uint8_t>>{{0x5a},{0x5a,0x80},{0x5a,0x82,0xff},{0x5a,2,1},{0x5a,0,0xff},{0x1f,0x80}})assert(!parse_tlv(data,parsed,message));
    std::vector<uint8_t> nested{0x5a,0};const uint8_t parent[]={0xe0};for(int i=0;i<10;++i){std::vector<uint8_t> next;append_tlv(next,parent,nested);nested=next;}assert(!parse_tlv(nested,parsed,message));
    uint16_t sw=0;
    assert(parse_terminal_capability_csim("+CSIM: 4,\"9000\"\r\nOK\r\n",sw,message)==CsimParseResult::success&&sw==0x9000);
    assert(parse_terminal_capability_csim("+CSIM: 4,\"6A82\"\r\nOK\r\n",sw,message)==CsimParseResult::status_error);
    for(const char* text:{"+CSIM: 6,\"9000\"\nOK","+CSIM: 4,\"zzzz\"\nOK","+CSIM: 4,\"9000\"\n+CSIM: 4,\"9000\"\nOK","+CSIM: 4,\"9000\"\nERROR","OK"})assert(parse_terminal_capability_csim(text,sw,message)!=CsimParseResult::success);
    puts("full eSIM codec: TLV sizes/truncation/nesting and CSIM status/malformed/duplicate responses passed");
}
