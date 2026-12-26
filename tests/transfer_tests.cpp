#include "TransferValidation.h"
#include "TransferTelemetry.h"
#include "DownloadResumeState.h"
#include <sstream>
#include <iostream>
int main(){using namespace rc::transfer;
    if(!validOffer(0,32768,0)||!validOffer(32769,32768,2)||validOffer(32769,32768,1)||validOffer(1,0,0)||validOffer(maxFileBytes+1,32768,1)||validOffer(maxFileBytes,1,maxFileBytes))return 1;
    if(!validChunk(32769,0,32768,0,0,32768)||!validChunk(32769,32768,32768,1,1,1)||validChunk(32769,0,32768,0,1,32768)||validChunk(32769,0,32768,0,0,1)||validChunk(32769,32768,32768,1,1,2)||validChunk(0,0,32768,0,0,1))return 2;
    const auto progress=estimateRate(512*1024,1024*1024,1000);
    if(progress.bytesPerSecond!=512*1024 || progress.etaSeconds!=1) return 3;
    const auto rounded=estimateRate(100,251,1000);
    if(rounded.etaSeconds!=2 || estimateRate(100,200,749).bytesPerSecond ||
       estimateRate(0,200,8000).etaSeconds || estimateRate(201,200,1000).bytesPerSecond ||
       estimateRate(200,200,1000).etaSeconds) return 4;
    const auto bounded=estimateRate(UINT64_MAX,UINT64_MAX,1000);
    if(bounded.bytesPerSecond!=1000000000000ULL || bounded.etaSeconds) return 5;
    constexpr auto chunk=downloadChunkBytes;
    if(!validDownloadPrefix(2ull*chunk,chunk) || validDownloadPrefix(chunk,chunk) ||
       validDownloadPrefix(2ull*chunk,chunk-1) || validDownloadPrefix(2ull*chunk,0) ||
       validDownloadPrefix(maxFileBytes+1,chunk) || validDownloadPrefix(maxFileBytes,maxDownloadPrefixBytes+chunk)) return 6;
    DownloadResumeTicket ticket{"C:\\RemoteControllerShare\\same.pdf",4ull*chunk,2ull*chunk,100,{}};
    auto hash=ticket.sha256; hash.back()=1;
    if(!ticket.matches(ticket.path,ticket.fileSize,2ull*chunk,ticket.sha256.data(),200) ||
       ticket.matches(ticket.path,ticket.fileSize,3ull*chunk,ticket.sha256.data(),200) ||
       ticket.matches(ticket.path,ticket.fileSize,chunk,hash.data(),200) ||
       ticket.matches("another.pdf",ticket.fileSize,chunk,ticket.sha256.data(),200) ||
       ticket.matches(ticket.path,ticket.fileSize,chunk,ticket.sha256.data(),100+downloadPauseMs) ||
       DownloadResumeTicket{}.matches(ticket.path,ticket.fileSize,chunk,ticket.sha256.data(),200)) return 7;
    std::istringstream document("synthetic invoice");
    std::atomic<bool> cancelled=false;
    CancelAwareBuffer prefix(document.rdbuf(),cancelled,9);
    std::istream restricted(&prefix);
    char buf[32]{};
    restricted.read(buf,sizeof(buf));
    if(restricted.gcount()!=9 || std::string(buf,9)!="synthetic" || prefix.bytesRead()!=9 ||
       document.tellg()!=9) return 8;
    CancelAwareBuffer reader(document.rdbuf(),cancelled);
    std::istream stoppable(&reader);
    stoppable.read(buf,1);
    cancelled=true;
    stoppable.read(buf,sizeof(buf));
    if(stoppable.gcount()!=0 || reader.bytesRead()!=1 || document.tellg()!=10) return 9;
    std::cout<<"Transfer bounds, pause identity, cancellation and throughput estimates passed\n";return 0;
}
