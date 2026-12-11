#!/usr/bin/env python3
"""Extended offline regression: production functions, captured I/O, independent assertions."""
import argparse
import json
from email import policy
from email.parser import Parser
from urllib.parse import parse_qs, urlparse
from host_regression import ROOT, source, function, functions, region, run_cpp

PUSH='components/idf_push/idf_push.cpp'
SMS='components/idf_sms/idf_sms.cpp'
WEB='components/idf_web/idf_web.cpp'
CONFIG='components/idf_config/idf_config.cpp'
UTIL='components/idf_logbuf/idf_util.cpp'
INCLUDES=['tests/host/stubs','components/idf_board/include','components/idf_config/include',
          'components/idf_push/include','components/idf_logbuf/include']
# -Wno-implicit-fallthrough：GCC 不识别上游 pdulib 里 `// [[fallthrough]]` 的注释写法（Zig/clang 的 -Wextra 不含此项）
PDU_FLAGS=['-Wno-sign-compare','-Wno-unused-parameter','-Wno-unused-but-set-variable','-Wno-vla','-Wno-implicit-fallthrough']


def push_protocol():
    fixture=source('tests/host/test_push_protocol.cpp')
    declarations=region(PUSH,'enum : uint8_t {','struct PushJob {')
    declarations+=region(PUSH,'struct BarkTarget {','static BarkTarget bark_target_from_channel')
    declarations+='constexpr uint32_t PUSH_RETRY_BASE_SEC=20,PUSH_RETRY_MAX_SEC=600;\n'
    names='json_escape html_escape json_prop url_encode is_url_like url_path_start url_path_without_query bark_url_path_is_push bark_url_has_key_path bark_push_endpoint bark_target_from_channel hex_value url_decode_component is_integer_literal bark_numeric_param bark_reserved_param apply_push_placeholders append_bark_params channel_valid parse_push_channel_token regex_search_case_insensitive idf_push_eval_forward_rules backoff_seconds send_to_channel'
    fixture=fixture.replace('// @declarations@',declarations).replace('// @functions@',
        functions(UTIL,'idf_util_json_escape_append idf_util_trim_copy')+
        function(CONFIG,'idf_config_translate_perl_classes')+functions(PUSH,names))
    rows=run_cpp('push_protocol',fixture,INCLUDES).splitlines()
    records=[]
    for row in rows:
        try: records.append(json.loads(row))
        except json.JSONDecodeError as exc:raise AssertionError('Production builder emitted invalid JSON: '+row) from exc
    assert len(records)==44
    message='[SIM2] 中文\n<&" {sender}'
    for r in records:
        if 'bark_numeric' in r:
            assert isinstance(r['bark_numeric']['badge'],str)
            continue
        kind=r['type'];raw=r['body']
        if kind==3:
            assert r['method']=='GET' and raw==''
            q=parse_qs(urlparse(r['url']).query);assert q['message']==[message] and q['receiver']==['+12345']
        elif kind==6:
            assert r['content_type']=='application/x-www-form-urlencoded'
            q=parse_qs(raw);assert message in q['desp'][0]
        else:
            d=json.loads(raw)
            if kind==1:assert d=={'sender':'A"&<','receiver':'+12345','message':message,'timestamp':'2026-10-18 12:00:00'}
            if kind==2:assert d['badge']==3 and d['group']=='hello world' and d['device_key']=='secret' and message in d['body']
            if kind==4:assert d['msgtype']=='text' and message in d['text']['content'] and 'sign=signed%2F%2B%3D' in r['url']
            if kind==5:assert d['channel']=='app' and '&lt;&amp;&quot;' in d['content'] and '<&"' not in d['content']
            if kind==7:assert d['s']=='A"&<' and d['m']==message and d['r']=='+12345'
            if kind==8:assert d['msg_type']=='text' and message in d['content']['text'] and d['sign']=='signed/+='
            if kind==9:assert d['priority']==5 and message in d['message']
            if kind==10:assert d['chat_id']=='secret' and message in d['text'] and r['url'].endswith('/botbot/sendMessage')
    print('40 channel/SIM/notification combinations, JSON/URL/HTML escaping, routing rules, retry bounds passed')


def smtp_protocol():
    names='smtp_final_line_code smtp_read_response smtp_code_ok smtp_expect smtp_command header_safe email_addr_only smtp_date_utc encode_subject_words base64_wrap76 send_smtp_email json_prop'
    fixture=source('tests/host/test_smtp_protocol.cpp').replace('// @functions@',
        functions(UTIL,'idf_util_json_escape_append idf_util_trim_copy')+functions(PUSH,names))
    rows=run_cpp('smtp_protocol',fixture,INCLUDES).splitlines()
    assert len(rows)==2
    for row in rows:
        mime=json.loads(row)['mime'];parsed=Parser(policy=policy.default).parsestr(mime[:-3])
        assert str(parsed['Subject'])=='中文 subject  Bcc: bad' and parsed['Bcc'] is None
        assert parsed.get_payload(decode=True).decode('utf-8')=='中文正文\n.line\r\n'
        for line in mime.split('\r\n\r\n')[1].splitlines():assert len(line)<=76
    print('SMTP 465/STARTTLS, response fragmentation/limits/deadline, failure phases, MIME/header/body passed')


def web_contracts():
    fixture=source('tests/host/test_web_contracts.cpp').replace('// @security@',functions(WEB,
        'auth_matches_config is_ap_open_uri origin_allowed reject_cross_origin check_auth check_csrf parse_int_strict parse_u32_strict'))
    fixture=fixture.replace('// @handlers@',functions(WEB,'handle_delete_message handle_resend_message'))
    print(run_cpp('web_contracts',fixture,INCLUDES+['components/idf_inbox/include']),end='')


def inbox_storage():
    print(run_cpp('inbox_storage',source('tests/host/test_inbox_storage.cpp'),
        INCLUDES+['components/idf_inbox','components/idf_inbox/include'],[UTIL]),end='')


def esim_codec():
    print(run_cpp('esim_codec',source('tests/host/test_esim_codec.cpp'),
        ['components/idf_esim/include','components/idf_logbuf/include'],['components/idf_esim/idf_esim_codec.cpp',UTIL]),end='')


def wifi_reconnect():
    fixture=source('tests/host/test_wifi_reconnect.cpp').replace('// @functions@',functions(
        'components/idf_wifi/idf_wifi.cpp','sta_can_connect wifi_event_handler reconnect_watchdog_cb'))
    print(run_cpp('wifi_reconnect',fixture),end='')


def incoming_calls():
    fixture=source('tests/host/test_incoming_calls.cpp')
    fixture=fixture.replace('// @utilities@',functions(UTIL,'idf_util_trim_copy idf_util_format_epoch_local'))
    fixture=fixture.replace('// @state@',region(SMS,'int64_t s_call_started_us','std::string parse_clip_number'))
    fixture=fixture.replace('// @functions@',functions(SMS,'starts_with canonical_phone number_blacklisted parse_clip_number query_clcc_number notify_incoming_call handle_call_urc_line flush_pending_call_notify'))
    print(run_cpp('incoming_calls',fixture,INCLUDES),end='')


def web_controls():
    fixture=source('tests/host/test_web_controls.cpp')
    fixture=fixture.replace('// @utilities@',functions(UTIL,'idf_util_json_escape_append idf_util_trim_copy')+
        functions(WEB,'json_prop hex_value url_decode parse_int_strict first_line_containing parse_cfun_mode_line'))
    fixture=fixture.replace('// @handlers@',functions(WEB,'valid_ussd_code run_ussd handle_at handle_flight handle_ussd'))
    print(run_cpp('web_controls',fixture,INCLUDES),end='')


def ota_rejection():
    fixture=source('tests/host/test_ota_rejection.cpp').replace('// @functions@',
        functions(UTIL,'idf_util_json_escape_append')+functions(WEB,'json_prop parse_multipart_boundary is_hex_sha256 hex_lower handle_ota_update'))
    print(run_cpp('ota_rejection',fixture,INCLUDES),end='')


def forward_completion():
    fixture=source('tests/host/test_forward_completion.cpp')
    fixture=fixture.replace('// @state@',region(PUSH,'struct ForwardCompletion {','struct TestJob {'))
    fixture=fixture.replace('// @functions@',functions(PUSH,'register_forward_completion_locked note_forward_target_success cancel_forward_completion_locked cancel_forward_completion'))
    print(run_cpp('forward_completion',fixture),end='')


def scheduled_actions():
    fixture=source('tests/host/test_scheduled_actions.cpp')
    fixture=fixture.replace('// @functions@',function(WEB,'sched_run_action'))
    print(run_cpp('scheduled_actions',fixture,INCLUDES),end='')


def sms_pipeline(blocker=False):
    names='starts_with hash32 seen_recently canonical_phone number_blacklisted is_valid_phone_number is_admin_sender admin_sms_task admin_reset_task process_admin_command process_sms_content sms_text_basic_gsm7 sms_split_parts sms_encode_one sms_response_error_line sms_submit_failure_detail idf_sms_send_text'
    fixture=source('tests/host/test_sms_pipeline.cpp').replace('// @functions@',functions(SMS,names))
    fixture=fixture.replace('// @utilities@',functions(UTIL,'idf_util_trim_copy idf_util_format_epoch_local'))
    print(run_cpp('sms_pipeline',fixture,INCLUDES+['components/idf_pdu/include'],
        ['components/idf_pdu/pdulib.cpp'],PDU_FLAGS+(['-DTEST_ADMIN_GENERATION'] if blocker else [])),end='')


def real_pdu():
    checks=[]
    def literal(value):return json.dumps(value,ensure_ascii=False)
    def deliver(text,udh=b'',gsm=False):
        if gsm:
            septets=[ord(c) for c in text]
            value=sum(v<<(7*i) for i,v in enumerate(septets))
            data=value.to_bytes((len(septets)*7+7)//8,'little');length=len(septets)
        else:data=udh+text.encode('utf-16-be');length=len(data)
        raw=bytes([0,0x40 if udh else 0,5,0x81,0x21,0x43,0xf5,0,0 if gsm else 8])+bytes.fromhex('62018121000023')+bytes([length])+data
        return raw.hex().upper()
    for text,udh,gsm,ref in [('Hello 123',b'',True,0),('中文😀',b'',False,0),
                              ('第一段',bytes([5,0,3,42,2,1]),False,42),('第二段',bytes([6,8,4,0x12,0x34,2,2]),False,0x1234)]:
        checks.append(f'assert(pdu.decodePDU({literal(deliver(text,udh,gsm))})); assert(std::string(pdu.getText())=={literal(text)}); assert(std::string(pdu.getSender())=="12345"); assert(pdu.getConcatInfo()[0]=={ref});')
    inputs=['Hello 123','A'*300,'中'*100,'😀'*72,'['*160,'`'+'a'*100]
    fixture='''#include <cassert>\n#include <cstring>\n#include <cstdio>\n#include <string>\n#include <vector>\n#include "pdulib.h"\n'''
    fixture+=functions(SMS,'sms_text_basic_gsm7 sms_split_parts')
    fixture+='int main(){PDU pdu(4096);pdu.setSCAnumber();\n'+'\n'.join(checks)
    fixture+='\nassert(pdu.encodePDU("bad","x")<0);assert(pdu.encodePDU("12345","x",1,0,0)<0);\n'
    for case,text in enumerate(inputs):
        fixture+='''{std::string text=TEXT;bool gsm=sms_text_basic_gsm7(text);auto parts=sms_split_parts(text,gsm,gsm?160:70);if(parts.size()>1)parts=sms_split_parts(text,gsm,gsm?152:66);
        std::string joined;for(size_t i=0;i<parts.size();++i){joined+=parts[i];bool multi=parts.size()>1;
        assert(pdu.encodePDU("12345",parts[i].c_str(),multi?0x1234:0,multi?parts.size():0,multi?i+1:0)>0);
        std::string hex=pdu.getSMS();assert(hex.back()==0x1a);hex.pop_back();printf("CASE %zu %s\\n",size_t(CASE),hex.c_str());}assert(joined==text);}
        '''.replace('TEXT',literal(text)).replace('CASE)',str(case)+')')
    fixture+='puts("DONE");}'
    rows=run_cpp('real_pdu',fixture,['components/idf_pdu/include'],['components/idf_pdu/pdulib.cpp'],PDU_FLAGS).splitlines()
    decoded={i:[] for i in range(len(inputs))}
    extensions={0x14:'^',0x28:'{',0x29:'}',0x2f:'\\',0x3c:'[',0x3d:'~',0x3e:']',0x40:'|',0x65:'€'}
    for row in rows:
        if row=='DONE':continue
        _,case,encoded=row.split();raw=bytes.fromhex(encoded);pos=raw[0]+1;fo=raw[pos];pos+=2
        digits=raw[pos];pos+=2+(digits+1)//2;pos+=1;dcs=raw[pos];length=raw[pos+1];payload=raw[pos+2:]
        header=payload[0]+1 if fo&0x40 else 0
        if header:assert payload[1:5]==bytes([8,4,0x12,0x34])
        if dcs==8:
            assert len(payload)==length and len(payload)<=140;text=payload[header:].decode('utf-16-be')
        else:
            assert dcs==0 and length<=160
            start=(header*8+6)//7;bits=int.from_bytes(payload,'little');septets=[(bits>>(7*i))&127 for i in range(start,length)];text='';escaped=False
            for value in septets:
                if escaped:text+=extensions[value];escaped=False
                elif value==27:escaped=True
                else:text+=chr(value)
            assert not escaped
        decoded[int(case)].append(text)
    for i,text in enumerate(inputs):assert ''.join(decoded[i])==text,(i,decoded[i])
    print('real PDU: independent GSM7/UCS2/emoji/8-bit+16-bit concat decode vectors and submitted multipart payload oracle passed')


SUITES={'push_protocol':push_protocol,'smtp_protocol':smtp_protocol,'web_contracts':web_contracts,
        'inbox_storage':inbox_storage,'esim_codec':esim_codec,'sms_pipeline':sms_pipeline,'real_pdu':real_pdu}
SUITES['admin_generation']=lambda:sms_pipeline(blocker=True)
SUITES.update(wifi_reconnect=wifi_reconnect,incoming_calls=incoming_calls,
              web_controls=web_controls,ota_rejection=ota_rejection,forward_completion=forward_completion,
              scheduled_actions=scheduled_actions)
if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--suite',choices=SUITES,required=True)
    args=parser.parse_args();SUITES[args.suite]()
