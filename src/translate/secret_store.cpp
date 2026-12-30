#include "secret_store.h"
#include "endpoint_policy.h"
#include <wincrypt.h>
#include <dpapi.h>

namespace md {
namespace {
struct DpapiOutput {
    DATA_BLOB blob{};
    ~DpapiOutput(){
        if(blob.pbData){SecureZeroMemory(blob.pbData,blob.cbData);LocalFree(blob.pbData);}
    }
};
struct Entropy {
    std::string bytes;
    DATA_BLOB blob;
    Entropy(TranslateProvider provider,std::wstring_view origin)
        :bytes("MadodraOverlay.ApiKey.v1|"+utf(providerKey(provider))+"|"+utf(origin)),
         blob{DWORD(bytes.size()),reinterpret_cast<BYTE*>(bytes.data())}{
        require(!origin.empty() && provider!=TranslateProvider::Local,"API 키 주소를 확인하세요.");
    }
};
void checkKey(std::wstring_view key){
    require(!key.empty() && key.size()<=4096 &&
            std::ranges::all_of(key,[](wchar_t c){return c>32 && c<127;}),"API 키 형식을 확인하세요.");
}
Str encode(const DATA_BLOB& blob){
    constexpr DWORD flags=CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF;
    DWORD n{};
    winrt::check_bool(CryptBinaryToStringW(blob.pbData,blob.cbData,flags,nullptr,&n));
    Str encoded(n,0);
    winrt::check_bool(CryptBinaryToStringW(blob.pbData,blob.cbData,flags,encoded.data(),&n));
    encoded.resize(n);
    return encoded;
}
}
Str protectApiKey(std::wstring_view key,TranslateProvider provider,std::wstring_view origin){
    checkKey(key);
    Entropy entropy(provider,origin);
    DATA_BLOB input{DWORD(key.size()*sizeof(wchar_t)),reinterpret_cast<BYTE*>(const_cast<wchar_t*>(key.data()))};
    DpapiOutput output;
    require(CryptProtectData(&input,nullptr,&entropy.blob,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output.blob)!=FALSE,
            "API 키를 암호화할 수 없습니다.");
    return encode(output.blob);
}
Result<SecretString> unprotectApiKey(std::wstring_view encoded,TranslateProvider provider,std::wstring_view origin){
    return attempt([&]{
        constexpr auto failure="저장된 API 키를 사용할 수 없습니다. 다시 입력하세요.";
        require(!encoded.empty() && encoded.size()<=32768 && encoded.size()%4==0,failure);
        std::vector<BYTE> decoded(encoded.size());
        DATA_BLOB input{DWORD(decoded.size()),decoded.data()};
        require(CryptStringToBinaryW(encoded.data(),DWORD(encoded.size()),CRYPT_STRING_BASE64|CRYPT_STRING_STRICT,
                input.pbData,&input.cbData,nullptr,nullptr) && encode(input)==encoded,failure);
        Entropy entropy(provider,origin);
        DpapiOutput out;
        require(CryptUnprotectData(&input,nullptr,&entropy.blob,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out.blob) &&
                out.blob.cbData && out.blob.cbData%sizeof(wchar_t)==0,failure);
        SecretString key(out.blob.cbData/sizeof(wchar_t));
        memcpy(key.data(),out.blob.pbData,out.blob.cbData);
        checkKey(key.view());
        return key;
    });
}
SecretString authorization(TranslateProvider provider,std::wstring_view key,std::wstring_view region){
    using enum TranslateProvider;
    if(provider==AzureTranslator || provider==GoogleTranslate || provider==PfnPlamo)require(!key.empty(),"API 키를 입력하세요.");
    if(key.empty())return SecretString{};
    checkKey(key);
    std::wstring_view prefix=L"Authorization: Bearer ",regionPrefix;
    if(provider==DeepL)prefix=L"Authorization: DeepL-Auth-Key ";
    if(provider==GoogleTranslate)prefix=L"X-Goog-Api-Key: ";
    if(provider==AzureTranslator){
        prefix=L"Ocp-Apim-Subscription-Key: ";
        validateAzureRegion(region);
        if(!region.empty())regionPrefix=L"\r\nOcp-Apim-Subscription-Region: ";
    }else region={};
    SecretString header(prefix.size()+key.size()+regionPrefix.size()+region.size()+2);
    auto end=std::ranges::copy(prefix,header.data()).out;
    end=std::ranges::copy(key,end).out;
    end=std::ranges::copy(regionPrefix,end).out;
    end=std::ranges::copy(region,end).out;
    end[0]=L'\r';end[1]=L'\n';
    return header;
}
}
