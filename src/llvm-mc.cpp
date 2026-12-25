#include <stdbool.h>
#include <string>

#include "llvm/MC/MCAsmBackend.h"
#include "llvm/MC/MCAsmInfo.h"
#include "llvm/MC/MCCodeEmitter.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCInstrInfo.h"
#include "llvm/MC/MCObjectFileInfo.h"
#include "llvm/MC/MCObjectWriter.h"
#include "llvm/MC/MCParser/MCAsmParser.h"
#include "llvm/MC/MCParser/MCTargetAsmParser.h"
#include "llvm/MC/MCRegisterInfo.h"
#include "llvm/MC/MCStreamer.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/TargetParser/Triple.h"

using namespace llvm;

extern "C" bool llvm_mc_assemble(const char* assembly, const char* triple,
                                 const char* output_path) {
    if (!assembly || !triple || !output_path)
        return false;

    // Initialize LLVM targets.
    InitializeAllTargetInfos();
    InitializeAllTargetMCs();
    InitializeAllAsmParsers();

    // Parse target triple.
    Triple target_triple(triple);

    std::string error;
    const Target* target = TargetRegistry::lookupTarget(target_triple, error);

    if (!target) {
        errs() << "LLVM MC: " << error << '\n';
        return false;
    }

    // Create target information.
    std::unique_ptr<MCRegisterInfo> mri(target->createMCRegInfo(target_triple));

    if (!mri) {
        errs() << "LLVM MC: failed to create register info\n";
        return false;
    }

    MCTargetOptions options;

    std::unique_ptr<MCAsmInfo> mai(
        target->createMCAsmInfo(*mri, target_triple, options));

    if (!mai) {
        errs() << "LLVM MC: failed to create assembly info\n";
        return false;
    }

    std::unique_ptr<MCInstrInfo> mcii(target->createMCInstrInfo());

    if (!mcii) {
        errs() << "LLVM MC: failed to create instruction info\n";
        return false;
    }

    std::unique_ptr<MCSubtargetInfo> sti(
        target->createMCSubtargetInfo(target_triple, "", ""));

    if (!sti) {
        errs() << "LLVM MC: failed to create subtarget info\n";
        return false;
    }

    // Create assembly source buffer.
    SourceMgr source_mgr;

    source_mgr.AddNewSourceBuffer(
        MemoryBuffer::getMemBufferCopy(assembly, "<assembly>"), SMLoc());

    // Create context.
    MCContext context(target_triple, *mai, *mri, *sti, &source_mgr, &options);

    std::unique_ptr<MCObjectFileInfo> mofi(
        target->createMCObjectFileInfo(context, false));

    context.setObjectFileInfo(mofi.get());

    // Open output object file.
    std::error_code ec;

    raw_fd_ostream output(output_path, ec);

    if (ec) {
        errs() << "LLVM MC: " << ec.message() << '\n';
        return false;
    }

    // Create backend.
    std::unique_ptr<MCAsmBackend> backend(
        target->createMCAsmBackend(*sti, *mri, options));

    if (!backend) {
        errs() << "LLVM MC: failed to create assembler backend\n";
        return false;
    }

    // Create object writer.
    std::unique_ptr<MCObjectWriter> writer(backend->createObjectWriter(output));

    // Create code emitter.
    std::unique_ptr<MCCodeEmitter> emitter(
        target->createMCCodeEmitter(*mcii, context));

    if (!emitter) {
        errs() << "LLVM MC: failed to create code emitter\n";
        return false;
    }

    // Create object streamer.
    std::unique_ptr<MCStreamer> streamer(target->createMCObjectStreamer(
        target_triple, context, std::move(backend), std::move(writer),
        std::move(emitter), *sti));

    if (!streamer) {
        errs() << "LLVM MC: failed to create object streamer\n";
        return false;
    }

    // Create assembly parser.
    std::unique_ptr<MCAsmParser> parser(
        createMCAsmParser(source_mgr, context, *streamer, *mai));

    if (!parser) {
        errs() << "LLVM MC: failed to create assembly parser\n";
        return false;
    }

    // Create target-specific parser.
    std::unique_ptr<MCTargetAsmParser> target_parser(
        target->createMCAsmParser(*sti, *parser, *mcii));

    if (!target_parser) {
        errs() << "LLVM MC: target does not support assembly parsing\n";
        return false;
    }

    parser->setTargetParser(*target_parser);

    // Assemble.
    bool failed = parser->Run(false);

    if (failed) {
        errs() << "LLVM MC: assembly failed\n";
        return false;
    }

    output.flush();

    if (output.has_error()) {
        errs() << "LLVM MC: failed writing object file\n";
        return false;
    }

    return true;
}
