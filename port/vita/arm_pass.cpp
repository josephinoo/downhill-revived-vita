/* An LLVM pass that takes one of the core's units, as the wasm build gives it to its back end, straight to ARM: no
   wasm2c between the game's code and the console (finding 299). Every function it can prove it understands is
   rewritten; the others stay in the recompiled core, and both call each other with wasm2c's names and signatures.

   - a function gets the core's instance as its first parameter, as wasm2c's have;
   - a load or store through a guest address goes through vita_pages (memory_access_vita.h). Locals whose address
     stays in the function live on the console's own stack; the others stay on the core's stack, at guest addresses;
   - the core's data has the addresses that the link gave it (table, made by build_arm.py from dhd.map);
   - shifts and conversions keep wasm's defined results where C leaves them open. */
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/Analysis/Utils/Local.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InlineAsm.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/Module.h"
#include "llvm/Passes/PassBuilder.h"
#if __has_include("llvm/Plugins/PassPlugin.h")
#include "llvm/Plugins/PassPlugin.h"
#else
#include "llvm/Passes/PassPlugin.h"
#endif
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
using namespace llvm;

namespace {
struct Table {   /* "i name index" (in the function table), "f name sig", "e name sig" (an import), "t sig table", "d object|name address", "m mangled name", "x name wasm2c's", "l unit|name 1" (unique static in the core) */
    std::map<std::string, std::string> functions, imports, tables, names, written;
    std::map<std::string, uint32_t> data, indices;
    std::set<std::string> locals;
    Table()
    {
        std::ifstream in(getenv("DHD_ARM_TABLE"));
        std::string line, kind, a, b;
        while (std::getline(in, line)) {
            std::istringstream s(line); s >> kind >> a >> b;
            if (kind == "f") functions[a] = b;
            else if (kind == "e") imports[a] = b;
            else if (kind == "t") tables[a] = b;
            else if (kind == "m") names[a] = b;
            else if (kind == "x") written[a] = b;
            else if (kind == "l") locals.insert(a);
            else if (kind == "i") indices[a] = (uint32_t)strtoul(b.c_str(), nullptr, 10);
            else data[a] = (uint32_t)strtoul(b.c_str(), nullptr, 16);
        }
        if (functions.empty()) report_fatal_error("DHD_ARM_TABLE: no functions");
    }
};

char letter(Type *t)
{
    if (t->isVoidTy()) return 'v';
    if (t->isPointerTy() || (t->isIntegerTy() && t->getIntegerBitWidth() <= 32)) return 'i';
    if (t->isIntegerTy(64)) return 'l';
    if (t->isFloatTy()) return 'f';
    if (t->isDoubleTy()) return 'd';
    return 0;
}
std::string signature(FunctionType *t)
{
    std::string s(1, letter(t->getReturnType()));
    for (Type *p : t->params()) s += letter(p);
    if (t->isVarArg()) s += 'i';   /* wasm's variable arguments: a pointer to them */
    return s.find('\0') != std::string::npos ? "" : s;
}

struct ArmPass : PassInfoMixin<ArmPass> {
    Table table;
    std::map<Function *, std::string> refused;
    std::set<GlobalVariable *> lost;
    uint32_t ps2_base = 0;
    MDNode *list_ps2 = nullptr, *list_mem = nullptr;

    std::string retail(Function *f)
    {
        auto it = table.names.find(f->getName().str());
        return it == table.names.end() ? f->getName().str() : it->second;
    }

    /* the function that a call names, whatever type the call gives it */
    static Function *target(CallBase *call) { return dyn_cast<Function>(call->getCalledOperand()); }

    
    std::string core(const std::string &name)   /* wasm2c's name for it */
    {
        auto it = table.written.find(name);
        return "w2c_core_" + (it == table.written.end() ? name : it->second);
    }

    static bool same(const std::string &call, const std::string &function)
    {
        return call == function || (!call.empty() && call[0] == 'v' && function.substr(1) == call.substr(1));
    }

    /* wasm's own vector instructions that the units use: a shuffle of bytes, and a sum of products */
    static bool vector(CallInst *call)
    {
        StringRef name = target(call)->getName();
        if (name == "llvm.wasm.shuffle") {
            for (unsigned n = 2; n < 18; n++) if (!isa<ConstantInt>(call->getArgOperand(n))) return false;
            return true;
        }
        return name == "llvm.wasm.dot";
    }
    static void plain(CallInst *call)
    {
        IRBuilder<> b(call);
        Value *x = call->getArgOperand(0), *y = call->getArgOperand(1), *made;
        if (target(call)->getName() == "llvm.wasm.shuffle") {
            SmallVector<int, 16> from;
            for (unsigned n = 2; n < 18; n++) from.push_back(cast<ConstantInt>(call->getArgOperand(n))->getZExtValue() & 31);
            made = b.CreateShuffleVector(x, y, from);
        } else {
            auto *wide = FixedVectorType::get(b.getInt32Ty(), 8);
            Value *p = b.CreateMul(b.CreateSExt(x, wide), b.CreateSExt(y, wide));
            made = b.CreateAdd(b.CreateShuffleVector(p, {0, 2, 4, 6}), b.CreateShuffleVector(p, {1, 3, 5, 7}));
        }
        call->replaceAllUsesWith(made); call->eraseFromParent();
    }

    /* a 128-bit integer is handed over as its two halves, the low one first, and given back through a pointer */
    static bool back(FunctionType *t) { return t->getReturnType()->isIntegerTy(128); }
    static FunctionType *halves(FunctionType *t)
    {
        SmallVector<Type *, 8> p;
        if (back(t)) p.push_back(PointerType::getUnqual(t->getContext()));
        for (Type *x : t->params()) {
            if (x->isIntegerTy(128)) p.append(2, Type::getInt64Ty(t->getContext()));
            else p.push_back(x);
        }
        return p.size() == t->getNumParams() ? t : FunctionType::get(back(t) ? Type::getVoidTy(t->getContext()) : t->getReturnType(), p, t->isVarArg());
    }
    static AttributeList moved(LLVMContext &c, AttributeList from, FunctionType *old, unsigned count)
    {
        AttributeList to = AttributeList::get(c, from.getFnAttrs(), back(old) ? AttributeSet() : from.getRetAttrs(), {});
        if (back(old)) to = to.removeFnAttribute(c, Attribute::Memory);
        for (unsigned i = 0, at = back(old); i < count; i++) {
            if (i < old->getNumParams() && old->getParamType(i)->isIntegerTy(128)) { at += 2; continue; }
            to = to.addParamAttributes(c, at++, AttrBuilder(c, from.getParamAttrs(i)));
        }
        return to;
    }
    static void split(Module &m)
    {
        LLVMContext &c = m.getContext();
        SmallVector<CallInst *, 16> calls;
        SmallVector<Function *, 16> functions;
        for (Function &f : m) {
            if (!f.isIntrinsic() && halves(f.getFunctionType()) != f.getFunctionType()) functions.push_back(&f);
            for (Instruction &i : instructions(f)) {
                auto *call = dyn_cast<CallInst>(&i);
                if (!call || call->isInlineAsm() || (target(call) && target(call)->isIntrinsic())) continue;
                if (halves(call->getFunctionType()) != call->getFunctionType()) calls.push_back(call);
            }
        }
        for (CallInst *call : calls) {
            IRBuilder<> b(call);
            FunctionType *old = call->getFunctionType();
            SmallVector<Value *, 8> args;
            if (back(old)) args.push_back(new AllocaInst(old->getReturnType(), 0, nullptr, Align(16), "", call->getFunction()->getEntryBlock().begin()));
            for (unsigned n = 0; n < call->arg_size(); n++) {
                Value *v = call->getArgOperand(n);
                if (n >= old->getNumParams() || !old->getParamType(n)->isIntegerTy(128)) { args.push_back(v); continue; }
                args.push_back(b.CreateTrunc(v, b.getInt64Ty()));
                args.push_back(b.CreateTrunc(b.CreateLShr(v, 64), b.getInt64Ty()));
            }
            CallInst *made = b.CreateCall(halves(old), call->getCalledOperand(), args);
            made->setAttributes(moved(c, call->getAttributes(), old, call->arg_size()));
            call->replaceAllUsesWith(back(old) ? (Value *)b.CreateAlignedLoad(old->getReturnType(), args[0], Align(16)) : made);
            call->eraseFromParent();
        }
        for (Function *f : functions) {
            FunctionType *old = f->getFunctionType();
            Function *n = Function::Create(halves(old), f->getLinkage(), "", &m);
            n->takeName(f);
            n->setComdat(f->getComdat());
            n->setAttributes(moved(c, f->getAttributes(), old, f->arg_size()));
            n->splice(n->begin(), f);
            unsigned at = back(old);
            if (back(old)) for (BasicBlock &bb : *n) if (auto *r = dyn_cast<ReturnInst>(bb.getTerminator())) {
                IRBuilder<> b(r);
                b.CreateAlignedStore(r->getReturnValue(), n->getArg(0), Align(16));
                b.CreateRetVoid(); r->eraseFromParent();
            }
            for (Argument &a : f->args()) {
                if (!a.getType()->isIntegerTy(128)) { a.replaceAllUsesWith(n->getArg(at++)); continue; }
                if (!n->isDeclaration()) {
                    IRBuilder<> b(&*n->getEntryBlock().getFirstNonPHIOrDbgOrAlloca());
                    Value *low = b.CreateZExt(n->getArg(at), a.getType()), *high = b.CreateZExt(n->getArg(at + 1), a.getType());
                    a.replaceAllUsesWith(b.CreateOr(low, b.CreateShl(high, 64)));
                }
                at += 2;
            }
            f->replaceAllUsesWith(n); f->eraseFromParent();
        }
    }

    static bool stack(CallInst *call)
    {
        const auto id = call->getIntrinsicID();
        return id == Intrinsic::stacksave || id == Intrinsic::stackrestore;
    }

    static bool escapes(Value *v)
    {
        for (User *u : v->users()) {
            if (isa<LoadInst>(u)) continue;
            if (auto *s = dyn_cast<StoreInst>(u)) { if (s->getValueOperand() == v) return true; continue; }
            if (isa<GetElementPtrInst>(u)) { if (escapes(u)) return true; continue; }
            if (auto *i = dyn_cast<IntrinsicInst>(u)) if (i->isLifetimeStartOrEnd() || isa<MemIntrinsic>(i)) continue;
            return true;
        }
        return false;
    }

    /* whether ARM would lay the type out otherwise: 16-byte quantities are aligned to 8 there */
    static bool moves(Type *t, const DataLayout &from, const DataLayout &to)
    {
        if (!t->isSized()) return false;
        if (from.getTypeAllocSize(t) != to.getTypeAllocSize(t)) return true;
        if (auto *a = dyn_cast<ArrayType>(t)) return moves(a->getElementType(), from, to);
        auto *s = dyn_cast<StructType>(t);
        for (unsigned i = 0; s && i < s->getNumElements(); i++)
            if (from.getStructLayout(s)->getElementOffset(i) != to.getStructLayout(s)->getElementOffset(i) || moves(s->getElementType(i), from, to)) return true;
        return false;
    }

    /* the game's structures keep the game's layout: what depends on it becomes bytes before the module is ARM's */
    static void keep_layout(Module &m, const DataLayout &arm)
    {
        const DataLayout game = m.getDataLayout();
        for (GlobalVariable &g : m.globals()) {
            if (!g.hasInitializer()) continue;
            if (moves(g.getValueType(), game, arm)) report_fatal_error(Twine("layout of ") + g.getName(), false);
            g.setInitializer(ConstantFoldConstant(g.getInitializer(), game));
        }
        for (Function &f : m) for (Instruction &i : make_early_inc_range(instructions(f))) {
            for (Use &o : i.operands()) if (auto *x = dyn_cast<ConstantExpr>(o)) o.set(ConstantFoldConstant(x, game));
            if (auto *g = dyn_cast<GetElementPtrInst>(&i)) {
                if (!moves(g->getSourceElementType(), game, arm)) continue;
                IRBuilder<> b(g);
                Value *p = b.CreatePtrAdd(g->getPointerOperand(), emitGEPOffset(&b, game, g), "", g->getNoWrapFlags());
                g->replaceAllUsesWith(p);
                g->eraseFromParent();
            } else if (auto *a = dyn_cast<AllocaInst>(&i)) {
                if (moves(a->getAllocatedType(), game, arm))
                    a->setAllocatedType(ArrayType::get(Type::getInt8Ty(m.getContext()), game.getTypeAllocSize(a->getAllocatedType()).getFixedValue()));
            } else if (moves(isa<StoreInst>(i) ? i.getOperand(0)->getType() : i.getType(), game, arm)) report_fatal_error("layout of a value", false);
        }
    }

    std::string why(Function &f)
    {
        if (signature(f.getFunctionType()).empty() && !f.hasLocalLinkage()) return "signature";
        if (!f.hasLocalLinkage()) {
            auto it = table.functions.find(retail(&f));
            if (it != table.functions.end() && it->second != signature(f.getFunctionType())) return "other signature in the core";
        }
        for (Instruction &i : instructions(f)) {
            for (Value *o : i.operands()) {
                auto *c = dyn_cast<Constant>(o);
                if (!c) continue;
                auto *call = dyn_cast<CallBase>(&i);
                if (call && isa<Function>(c) && call->getCalledOperand() == c) continue;
                SmallVector<Constant *, 8> todo{c};
                while (!todo.empty()) {
                    Constant *x = todo.pop_back_val();
                    if (isa<Function>(x)) return "a function's address";
                    if (auto *g = dyn_cast<GlobalVariable>(x)) { if (lost.count(g)) return "data " + g->getName().str(); continue; }
                    if (isa<BlockAddress>(x)) return "a label's address";
                    for (Value *y : x->operands()) if (auto *z = dyn_cast<Constant>(y)) todo.push_back(z);
                }
            }
            if (isa<InvokeInst>(i) || isa<CallBrInst>(i) || isa<VAArgInst>(i)) return "instruction";
            auto *call = dyn_cast<CallInst>(&i);
            if (!call) continue;
            if (call->isInlineAsm()) {
                if (!cast<InlineAsm>(call->getCalledOperand())->getAsmString().empty()) return "assembly";
                continue;
            }
            Function *to = target(call);
            if (to && to->isIntrinsic()) {
                if (isa<VAStartInst>(call) || isa<VAEndInst>(call) || isa<VACopyInst>(call) || stack(call)) continue;
                if (vector(call)) continue;
                if (to->getName().starts_with("llvm.wasm.")) return to->getName().str();
                if (isa<MemIntrinsic>(call) || call->getIntrinsicID() == Intrinsic::lifetime_start || call->getIntrinsicID() == Intrinsic::lifetime_end) continue;
                if (call->getIntrinsicID() == Intrinsic::prefetch) continue;
                if (call->getIntrinsicID() == Intrinsic::ptrmask) continue;   /* arithmetic: nothing is read there */
                for (Value *v : call->args()) if (v->getType()->isPointerTy()) return to->getName().str();
                continue;
            }
            std::string sig = signature(call->getFunctionType());
            /* the unit's own function takes what it likes, vectors too: nothing outside calls it */
            if (sig.empty() && !(to && to->hasLocalLinkage())) return "a call's signature: " + (to ? to->getName().str() : "indirect");
            if (!to) {
                if (isa<Constant>(call->getCalledOperand())) return "a constant callee";
                if (!table.tables.count(sig)) return "no table for " + sig;
                continue;
            }
            if (call->getFunctionType()->isVarArg())
                for (Value *v : call->args()) if (!letter(v->getType()) || v->getType()->isFloatTy()) return "a call's signature: " + to->getName().str();
            if (to->getFunctionType() != call->getFunctionType() && (sig.empty() || !same(sig, signature(to->getFunctionType()))) && !to->isDeclaration())
                return "a call of another type";
            if (!to->isDeclaration() && !refused.count(to)) continue;
            if (to->hasLocalLinkage()) return "calls " + to->getName().str();
            auto known = table.functions.find(retail(to)), import = table.imports.find(retail(to));
            if (known != table.functions.end() ? !same(sig, known->second) : import == table.imports.end() || !same(sig, import->second))
                return "calls " + retail(to);
        }
        return "";
    }

    static AttributeList extensions(LLVMContext &c, AttributeList from, unsigned count, bool shifted)
    {
        AttributeList to;
        auto keep = [&](AttributeSet s, unsigned at) {
            for (auto k : {Attribute::SExt, Attribute::ZExt}) if (s.hasAttribute(k)) to = to.addAttributeAtIndex(c, at, k);
        };
        keep(from.getRetAttrs(), AttributeList::ReturnIndex);
        for (unsigned i = 0; i < count; i++) keep(from.getParamAttrs(i), AttributeList::FirstArgIndex + i + shifted);
        return to;
    }

    static FunctionType *with_instance(FunctionType *t)
    {
        SmallVector<Type *, 8> p{PointerType::getUnqual(t->getContext())};
        p.append(t->param_begin(), t->param_end());
        if (t->isVarArg()) p.push_back(p[0]);
        return FunctionType::get(t->getReturnType(), p, false);
    }

    Value *host(IRBuilder<> &b, Module &m, Value *guest)
    {
        LLVMContext &c = m.getContext();
        ArrayType *pages = ArrayType::get(b.getPtrTy(), 1024);
        Constant *table = m.getOrInsertGlobal("vita_pages", pages);
        Value *at = b.CreatePtrToInt(guest, b.getInt32Ty());
        LoadInst *page = b.CreateLoad(b.getPtrTy(), b.CreateInBoundsGEP(pages, table, {b.getInt32(0), b.CreateLShr(at, 22)}));
        page->setMetadata(LLVMContext::MD_invariant_load, MDNode::get(c, {}));
        return b.CreateGEP(b.getInt8Ty(), page, at);
    }

    /* guest_memory_vita.c maps the whole module region [0x70000000, 0x78000000) in one contiguous block. */
    Value *module_host(IRBuilder<> &b, Module &m, Value *guest)
    {
        LLVMContext &c = m.getContext();
        ArrayType *pages = ArrayType::get(b.getPtrTy(), 1024);
        Constant *table = m.getOrInsertGlobal("vita_pages", pages);
        LoadInst *page = b.CreateLoad(b.getPtrTy(), b.CreateInBoundsGEP(pages, table, {b.getInt32(0), b.getInt32(0x70000000u >> 22)}));
        page->setMetadata(LLVMContext::MD_invariant_load, MDNode::get(c, {}));
        return b.CreateGEP(b.getInt8Ty(), page, b.CreatePtrToInt(guest, b.getInt32Ty()));
    }

    bool own(Value *p)
    {
        const Value *o = getUnderlyingObject(p, 0);
        return isa<AllocaInst>(o) || isa<GlobalVariable>(o);
    }

    /* The register that a number was made from by adding constants, which go to offset (up to 32 KiB). Not below zero
       unless told: memory goes on after an object's start, but a stack's top may be where its piece of memory ends. */
    static Value *apart(IRBuilder<> &b, Value *v, APInt &offset, bool below = false)
    {
        APInt so_far = offset;
        for (Value *at = v;;) {
            auto *op = dyn_cast<BinaryOperator>(at);
            auto *by = op ? dyn_cast<ConstantInt>(op->getOperand(1)) : nullptr;
            if (!by) return v;
            if (op->getOpcode() == Instruction::Add) {
                so_far += by->getValue();
                at = op->getOperand(0);
            } else if (op->getOpcode() == Instruction::And && by->getSExtValue() == -16) {   /* lq, sq: x & ~15 */
                APInt more(32, 0);
                Value *of = apart(b, op->getOperand(0), more, below);
                if (of == op->getOperand(0) || more.getZExtValue() & 15) return v;
                so_far += more;
                at = b.CreateAnd(of, by);
            } else return v;
            if (so_far.sge(32768) || so_far.slt(-32768)) return v;
            if (below || !so_far.isNegative()) { v = at; offset = so_far; }
        }
    }
    /* The test for I/O (PS2_VITA_IO) of a moved pointer is that of the pointer: an object is on one side of it. */
    static void test_the_base(Function *f)
    {
        for (Instruction &i : instructions(f)) {
            auto *test = dyn_cast<ICmpInst>(&i);
            auto *size = test && test->getPredicate() == ICmpInst::ICMP_ULT ? dyn_cast<ConstantInt>(test->getOperand(1)) : nullptr;
            auto *from = size && size->getValue() == 0x04000000 ? dyn_cast<BinaryOperator>(test->getOperand(0)) : nullptr;
            auto *start = from && from->getOpcode() == Instruction::Add ? dyn_cast<ConstantInt>(from->getOperand(1)) : nullptr;
            if (!start || start->getValue() != (uint32_t)-0x10000000) continue;
            IRBuilder<> b(from);
            APInt offset(32, 0);
            Value *base = apart(b, from->getOperand(0), offset, true);
            if (base != from->getOperand(0) && !isa<Constant>(base)) { b.SetInsertPoint(test); test->setOperand(0, b.CreateAdd(base, start)); }
        }
    }

    /* The register file and the scratchpad keep their host addresses in registers of recompiled code: hidden from the
       optimizer, which would otherwise make each field's address of two halves and a sum. */
    std::map<std::pair<Function *, uint32_t>, Value *> anchors;
    Value *anchor(Instruction *i, Module &m, uint32_t block)
    {
        Function *f = i->getFunction();
        Value *&at = anchors[{f, block}];
        if (!at) {
            IRBuilder<> b(&*f->getEntryBlock().getFirstNonPHIOrDbgOrAlloca());
            Type *ptr = b.getPtrTy();
            Value *address = host(b, m, ConstantExpr::getIntToPtr(b.getInt32(block), ptr));
            auto *call = b.CreateCall(InlineAsm::get(FunctionType::get(ptr, {ptr}, false), "", "=r,0", false), {address});
            call->setDoesNotAccessMemory(); call->setDoesNotThrow();
            at = call;
        }
        return at;
    }

    bool tag_memory(Instruction *i) { return ps2_base && (isa<LoadInst>(i) || isa<StoreInst>(i)); }

    /* Whether p may be into ps2 by a variable index (ps2.vf[reg], in ps2asm.c): that is no guest memory. */
    bool may_be_ps2(const Value *p) const
    {
        SmallVector<const Value *, 4> from;
        getUnderlyingObjects(p, from);
        for (const Value *v : from) {
            if (isa<Constant>(v)) return true;
            auto *cast = dyn_cast<IntToPtrInst>(v);
            auto *sum = cast ? dyn_cast<BinaryOperator>(cast->getOperand(0)) : nullptr;
            if (sum) for (const Value *part : sum->operands())
                if (auto *at = dyn_cast<ConstantInt>(part)) if (at->getZExtValue() - ps2_base < 4096) return true;
        }
        return false;
    }

    void translate(Module &m, Instruction *i, unsigned operand)
    {
        Value *p = i->getOperand(operand);
        if (own(p)) return;
        IRBuilder<> b(i);
        APInt offset(32, 0);
        Value *base = p->stripAndAccumulateConstantOffsets(m.getDataLayout(), offset, true);
        /* recompiled MIPS code has its bases as numbers: base register + offset */
        Value *number = nullptr;
        if (auto *cast = dyn_cast<IntToPtrInst>(base)) if (cast->getOperand(0)->getType()->isIntegerTy(32)) number = apart(b, cast->getOperand(0), offset);
        if (number && !isa<Constant>(number) && number != llvm::cast<IntToPtrInst>(base)->getOperand(0)) {
            base = number;
            i->setOperand(operand, b.CreateGEP(b.getInt8Ty(), host(b, m, b.CreateIntToPtr(base, b.getPtrTy())), b.getInt32((uint32_t)offset.getSExtValue())));
            if (tag_memory(i)) {
                i->setMetadata(LLVMContext::MD_alias_scope, list_mem);
                i->setMetadata(LLVMContext::MD_noalias, list_ps2);
            }
            return;
        }
        const bool tag = tag_memory(i), indexed = tag && may_be_ps2(base);
        /* the fields of one object share one lookup: it is in one piece of the console's memory */
        if (isa<ConstantExpr>(base)) {
            auto *cast = llvm::cast<ConstantExpr>(base);
            auto *at = cast->getOpcode() == Instruction::IntToPtr ? dyn_cast<ConstantInt>(cast->getOperand(0)) : nullptr;
            if (at) {   /* data of the core: the lookup is by 4 KiB, which one register then reaches */
                const uint32_t where = (uint32_t)at->getZExtValue() + (uint32_t)offset.getSExtValue();
                Value *block = ConstantExpr::getIntToPtr(b.getInt32(where & ~4095u), b.getPtrTy());
                /* vldr reaches 1020 bytes: the VU0 registers, 1 KiB into ps2, have an address of their own */
                const uint32_t kept = !ps2_base ? 0 : where >> 12 == 0x70000 ? 0x70000000 : where < ps2_base || where >= ps2_base + 4096 ? 0 :
                                      where < ps2_base + 1024 ? ps2_base : ps2_base + 1024;
                i->setOperand(operand, kept ? b.CreateGEP(b.getInt8Ty(), anchor(i, m, kept), b.getInt32(where - kept))
                                            : b.CreateGEP(b.getInt8Ty(), host(b, m, block), b.getInt32(where & 4095)));
                if (tag) {
                    const bool is_ps2 = where >= ps2_base && where < ps2_base + 4096;
                    i->setMetadata(LLVMContext::MD_alias_scope, is_ps2 ? list_ps2 : list_mem);
                    i->setMetadata(LLVMContext::MD_noalias, is_ps2 ? list_mem : list_ps2);
                }
                return;
            }
        }
        const Value *under = getUnderlyingObject(p, 0);
        if (auto *ce = dyn_cast<ConstantExpr>(under))
            if (ce->getOpcode() == Instruction::IntToPtr)
                if (auto *ci = dyn_cast<ConstantInt>(ce->getOperand(0))) {
                    uint32_t a = (uint32_t)ci->getZExtValue();
                    if (a >= 0x70000000u && a < 0x78000000u) {
                        i->setOperand(operand, module_host(b, m, p));
                        if (tag && !indexed) {
                            i->setMetadata(LLVMContext::MD_alias_scope, list_mem);
                            i->setMetadata(LLVMContext::MD_noalias, list_ps2);
                        }
                        return;
                    }
                }
        if (isa<Constant>(base) || offset.getSExtValue() < 0 || offset.getSExtValue() >= 4096) i->setOperand(operand, host(b, m, p));
        else i->setOperand(operand, b.CreateGEP(b.getInt8Ty(), host(b, m, base), b.getInt32((uint32_t)offset.getZExtValue())));
        if (tag && !indexed) {
            i->setMetadata(LLVMContext::MD_alias_scope, list_mem);
            i->setMetadata(LLVMContext::MD_noalias, list_ps2);
        }
    }

    void convert(Module &m, Function *f, Value *instance, std::map<Function *, Function *> &made)
    {
        LLVMContext &c = m.getContext();
        /* a structure passed by value is wasm's pointer to the caller's own copy */
        SmallVector<CallInst *, 8> copies;
        for (Instruction &i : instructions(f)) if (auto *call = dyn_cast<CallInst>(&i)) copies.push_back(call);
        for (CallInst *&call : copies) {
            IRBuilder<> at(call);
            if (isa<VAStartInst>(call)) at.CreateStore(f->getArg(f->arg_size() - 1), call->getArgOperand(0));
            else if (isa<VACopyInst>(call)) at.CreateStore(at.CreateLoad(at.getPtrTy(), call->getArgOperand(1)), call->getArgOperand(0));
            if (isa<VAStartInst>(call) || isa<VACopyInst>(call) || isa<VAEndInst>(call)) { call->eraseFromParent(); call = nullptr; continue; }
            if (target(call) && target(call)->isIntrinsic()) { if (vector(call)) { plain(call); call = nullptr; } continue; }
            FunctionType *type = call->getFunctionType();
            if (!type->isVarArg() || call->isInlineAsm()) continue;
            /* wasm's variable arguments: one after another in the caller's stack, each at its own alignment */
            SmallVector<Value *, 8> args(call->arg_begin(), call->arg_begin() + type->getNumParams());
            SmallVector<uint64_t, 8> offsets;
            uint64_t size = 0;
            for (unsigned n = type->getNumParams(); n < call->arg_size(); n++) {
                const uint64_t bytes = call->isByValArgument(n) ? 4 : m.getDataLayout().getTypeAllocSize(call->getArgOperand(n)->getType()).getFixedValue();
                size = alignTo(size, bytes); offsets.push_back(size); size += bytes;
            }
            Value *list = ConstantPointerNull::get(at.getPtrTy());
            if (size) {
                list = new AllocaInst(ArrayType::get(at.getInt8Ty(), size), 0, nullptr, Align(16), "", f->getEntryBlock().begin());
                for (unsigned n = 0; n < offsets.size(); n++)
                    at.CreateStore(call->getArgOperand(type->getNumParams() + n), at.CreateConstGEP1_32(at.getInt8Ty(), list, offsets[n]));
            }
            args.push_back(list);
            SmallVector<Type *, 8> types;
            for (Value *v : args) types.push_back(v->getType());
            CallInst *fixed = at.CreateCall(FunctionType::get(type->getReturnType(), types, false), call->getCalledOperand(), args);
            fixed->setAttributes(call->getAttributes().removeParamAttribute(c, args.size() - 1, Attribute::ByVal));
            call->replaceAllUsesWith(fixed); call->eraseFromParent(); call = fixed;
        }
        for (CallInst *call : copies) if (call) for (unsigned n = 0; n < call->arg_size(); n++) {
            if (!call->isByValArgument(n)) continue;
            Type *what = call->getParamByValType(n);
            const Align align = std::max(call->getParamAlign(n).valueOrOne(), m.getDataLayout().getABITypeAlign(what));
            auto *copy = new AllocaInst(what, 0, nullptr, align, "", f->getEntryBlock().begin());
            IRBuilder<>(call).CreateMemCpy(copy, align, call->getArgOperand(n), MaybeAlign(1), m.getDataLayout().getTypeAllocSize(what).getFixedValue());
            call->setArgOperand(n, copy);
        }
        /* locals that others may see: the core's stack */
        SmallVector<AllocaInst *, 8> seen, late;   /* late: of a size only known there */
        for (Instruction &i : instructions(f)) if (auto *a = dyn_cast<AllocaInst>(&i)) {
            if (!a->isStaticAlloca()) late.push_back(a);
            else if (escapes(a)) seen.push_back(a);
        }
        for (AllocaInst *a : seen) {
            SmallVector<Instruction *, 4> marks;
            for (User *u : a->users()) if (auto *l = dyn_cast<IntrinsicInst>(u)) if (l->isLifetimeStartOrEnd()) marks.push_back(l);
            for (Instruction *l : marks) l->eraseFromParent();
        }
        IRBuilder<> b(&*f->getEntryBlock().getFirstNonPHIOrDbgOrAlloca());
        Type *i32 = b.getInt32Ty(), *ptr = b.getPtrTy();
        if (!seen.empty() || !late.empty()) {
            uint64_t size = 0, align = 16;
            SmallVector<uint64_t, 8> at;
            for (AllocaInst *a : seen) {
                uint64_t want = a->getAlign().value();
                align = std::max(align, want);
                size = alignTo(size, want); at.push_back(size);
                size += a->getAllocationSize(m.getDataLayout())->getFixedValue();
            }
            Value *slot = b.CreateConstGEP1_32(b.getInt8Ty(), instance, 4), *before = b.CreateLoad(i32, slot);
            Value *now = b.CreateAnd(b.CreateSub(before, b.getInt32(alignTo(size, align))), b.getInt32(-(uint32_t)align));
            b.CreateStore(now, slot);
            for (unsigned n = 0; n < seen.size(); n++) {
                seen[n]->replaceAllUsesWith(b.CreateIntToPtr(b.CreateAdd(now, b.getInt32(at[n])), ptr));
                seen[n]->eraseFromParent();
            }
            for (AllocaInst *a : late) {
                IRBuilder<> at(a);
                const uint64_t each = m.getDataLayout().getTypeAllocSize(a->getAllocatedType()).getFixedValue(), whole = std::max<uint64_t>(16, a->getAlign().value());
                Value *bytes = at.CreateMul(at.CreateZExtOrTrunc(a->getArraySize(), i32), at.getInt32(each));
                Value *low = at.CreateAnd(at.CreateSub(at.CreateLoad(i32, slot), bytes), at.getInt32(-(uint32_t)whole));
                at.CreateStore(low, slot);
                a->replaceAllUsesWith(at.CreateIntToPtr(low, ptr)); a->eraseFromParent();
            }
            SmallVector<CallInst *, 4> marks;
            for (Instruction &i : instructions(f)) if (auto *call = dyn_cast<CallInst>(&i)) if (stack(call)) marks.push_back(call);
            for (CallInst *call : marks) {
                IRBuilder<> at(call);
                if (call->getIntrinsicID() == Intrinsic::stacksave) call->replaceAllUsesWith(at.CreateIntToPtr(at.CreateLoad(i32, slot), ptr));
                else at.CreateStore(at.CreatePtrToInt(call->getArgOperand(0), i32), slot);
                call->eraseFromParent();
            }
            for (BasicBlock &bb : *f) if (auto *r = dyn_cast<ReturnInst>(bb.getTerminator())) IRBuilder<>(r).CreateStore(before, slot);
        }
        SmallPtrSet<Instruction *, 8> ours;   /* the instance's own fields: the console's addresses */
        for (User *u : instance->users()) {
            ours.insert(cast<Instruction>(u));
            for (User *w : u->users()) if (auto *i = dyn_cast<Instruction>(w)) if (isa<LoadInst>(i) || isa<StoreInst>(i)) ours.insert(i);
        }
        SmallVector<Instruction *, 256> all;
        for (Instruction &i : instructions(f)) if (!ours.count(&i)) all.push_back(&i);
        for (Instruction *i : all) {
            if (isa<LoadInst>(i)) translate(m, i, LoadInst::getPointerOperandIndex());
            else if (isa<StoreInst>(i)) translate(m, i, StoreInst::getPointerOperandIndex());
            else if (isa<AtomicRMWInst>(i)) translate(m, i, AtomicRMWInst::getPointerOperandIndex());
            else if (isa<AtomicCmpXchgInst>(i)) translate(m, i, AtomicCmpXchgInst::getPointerOperandIndex());
            else if (i->isShift() && i->getType()->isIntegerTy() && !isa<Constant>(i->getOperand(1)))
                i->setOperand(1, IRBuilder<>(i).CreateAnd(i->getOperand(1), i->getType()->getIntegerBitWidth() <= 32 ? 31 : 63));
            else if (isa<FPToSIInst>(i) || isa<FPToUIInst>(i)) {
                IRBuilder<> at(i);
                /* a narrower integer is the low bits of the 32-bit one, as on wasm and the EE */
                Type *whole = i->getType()->getScalarSizeInBits() >= 32 ? i->getType() : i->getType()->getWithNewBitWidth(32);
                Value *v = at.CreateIntrinsic(isa<FPToSIInst>(i) ? Intrinsic::fptosi_sat : Intrinsic::fptoui_sat,
                                              {whole, i->getOperand(0)->getType()}, {i->getOperand(0)});
                v = at.CreateTrunc(v, i->getType());
                i->replaceAllUsesWith(v); i->eraseFromParent();
            } else if (auto *call = dyn_cast<CallInst>(i)) {
                if (call->isInlineAsm()) continue;
                Function *to = target(call);
                if (to && to->isIntrinsic()) {
                    if (auto *t = dyn_cast<MemTransferInst>(call)) { translate(m, t, 0); translate(m, t, 1); }
                    else if (isa<MemIntrinsic>(call) || call->getIntrinsicID() == Intrinsic::prefetch) translate(m, call, 0);
                    continue;
                }
                if (to && to->isDeclaration() && to->getName() == "host_vu0_run") continue;   /* the console's own, thousands of times a picture: not by way of the core's import */
                IRBuilder<> at(call);
                FunctionType *type = with_instance(call->getFunctionType());
                Value *first = instance, *callee;
                if (!to) {
                    auto slot_of = m.getOrInsertFunction("arm_table_" + table.tables[signature(call->getFunctionType())], ptr, ptr, i32);
                    Value *slot = at.CreateCall(slot_of, {instance, at.CreatePtrToInt(call->getCalledOperand(), i32)});
                    callee = at.CreateLoad(ptr, slot);
                    first = at.CreateLoad(ptr, at.CreateConstGEP1_32(at.getInt8Ty(), slot, 8));
                } else if (made.count(to)) callee = made[to];
                else {
                    std::string name = retail(to);
                    if (!table.functions.count(name)) { name = "w2c_env_" + name; first = at.CreateLoad(ptr, instance); }
                    else name = core(name);
                    callee = m.getOrInsertFunction(name, type).getCallee();
                }
                SmallVector<Value *, 8> args{first};
                args.append(call->arg_begin(), call->arg_end());
                CallInst *fresh = at.CreateCall(type, callee, args);
                fresh->setAttributes(extensions(c, call->getAttributes(), call->arg_size(), true));
                call->replaceAllUsesWith(fresh); call->eraseFromParent();
            }
        }
    }

    PreservedAnalyses run(Module &m, ModuleAnalysisManager &)
    {
        LLVMContext &c = m.getContext();
        const char *unit = getenv("DHD_ARM_UNIT");
        const bool count = getenv("DHD_ARM_REPORT") != nullptr;
        for (const char *n : {"llvm.used", "llvm.compiler.used", "llvm.global_ctors"}) if (auto *g = m.getNamedGlobal(n)) g->eraseFromParent();
        for (GlobalAlias &a : make_early_inc_range(m.aliases())) { a.replaceAllUsesWith(a.getAliaseeObject()); a.eraseFromParent(); }
        split(m);
        SmallVector<GlobalVariable *, 64> data;
        for (GlobalVariable &g : m.globals()) data.push_back(&g);
        for (GlobalVariable *g : data) {
            std::string name = g->getName().str();
            auto at = table.data.find(std::string(unit) + "|" + name);
            if (at == table.data.end() && !g->hasLocalLinkage()) at = table.data.find("|" + name);
            uint32_t address = at == table.data.end() ? 0 : at->second;
            if (!address && StringRef(name).starts_with("D_") && name.size() == 10) {
                address = (uint32_t)strtoul(name.c_str() + 2, nullptr, 16);
                if (address < 0x02000000) address += 0x08000000;
            }
            const bool text = g->hasInitializer() && g->isConstant() && isa<ConstantDataArray>(g->getInitializer()) && g->hasPrivateLinkage();
            if (address && !text) g->replaceAllUsesWith(ConstantExpr::getIntToPtr(ConstantInt::get(Type::getInt32Ty(c), address), g->getType()));
            else if (!g->hasInitializer() || !g->hasLocalLinkage()) lost.insert(g);
            else if (!g->isConstant()) {
                /* the core's compiler left no such variable, whole ("name") or in parts ("name.1"): nothing there has it */
                auto part = table.data.lower_bound(std::string(unit) + "|" + name + ".");
                if (part != table.data.end() && StringRef(part->first).starts_with(std::string(unit) + "|" + name + ".")) lost.insert(g);
            }
        }
        auto owned = [&](Function *f) {
            return !f->hasLocalLinkage() || (unit && table.locals.count(std::string(unit) + "|" + retail(f)));
        };
        /* a function's address is its place in the core's table */
        SmallVector<Function *, 64> named;
        for (Function &f : m) if (!f.isIntrinsic() && f.hasAddressTaken() && table.indices.count(retail(&f)) && owned(&f)) named.push_back(&f);
        for (Function *f : named) {
            Function *calls = Function::Create(f->getFunctionType(), GlobalValue::ExternalLinkage, "calls", &m);
            f->replaceUsesWithIf(calls, [](Use &u) { auto *call = dyn_cast<CallBase>(u.getUser()); return call && call->isCallee(&u); });
            f->replaceAllUsesWith(ConstantExpr::getIntToPtr(ConstantInt::get(Type::getInt32Ty(c), table.indices[retail(f)]), f->getType()));
            calls->replaceAllUsesWith(f);
            calls->eraseFromParent();
        }
        SmallVector<Function *, 64> bodies;
        for (Function &f : m) if (!f.isDeclaration()) bodies.push_back(&f);
        for (bool again = true; again;) {
            again = false;
            for (Function *f : bodies) if (!refused.count(f)) {
                std::string reason = why(*f);
                if (!reason.empty()) { refused[f] = reason; again = true; }
            }
        }
        std::map<Function *, Function *> made;
        for (Function *f : bodies) {
            if (count) fprintf(stderr, "%s\t%s\t%s\n", refused.count(f) ? "core" : "arm", retail(f).c_str(), refused[f].c_str());
            if (count && refused[f].empty()) refused.erase(f);
            if (refused.count(f)) continue;
            const std::string name = retail(f);
            auto it = table.functions.find(name);
            const bool known = it != table.functions.end() && (!f->hasLocalLinkage() || (owned(f) && it->second == signature(f->getFunctionType())));
            Function *n = Function::Create(with_instance(f->getFunctionType()), known ? GlobalValue::ExternalLinkage : GlobalValue::InternalLinkage,
                                           known ? core(name) : (f->getName() + ".arm").str(), &m);
            n->setAttributes(extensions(c, f->getAttributes(), f->arg_size(), true));
            for (auto k : {Attribute::NoInline, Attribute::AlwaysInline, Attribute::NullPointerIsValid, Attribute::NoReturn})
                if (f->hasFnAttribute(k)) n->addFnAttr(k);
            n->addFnAttr(Attribute::NoUnwind);
            made[f] = n;
        }
        for (auto &[f, n] : made) {
            n->splice(n->begin(), f);
            for (unsigned i = 0; i < f->arg_size(); i++) { f->getArg(i)->replaceAllUsesWith(n->getArg(i + 1)); n->getArg(i + 1)->takeName(f->getArg(i)); }
        }
        /* In the game's own code, compiled or recompiled, and ps2asm.c, guest loads and stores never reach the register file ps2.
           The scopes have the same names in each unit: they hold after a routine of ps2asm.c went into the game's function. */
        ps2_base = 0; list_ps2 = list_mem = nullptr;
        if (unit && (StringRef(unit).starts_with("recomp/") || StringRef(unit).starts_with("src/") || StringRef(unit) == "port/runtime/ps2asm.c")) {
            auto pit = table.data.find("|ps2");
            if (pit != table.data.end() && pit->second) {
                ps2_base = pit->second;
                MDNode *dom = MDNode::get(c, {MDString::get(c, "dhd.guest")});
                MDNode *sp = MDNode::get(c, {MDString::get(c, "dhd.ps2"), dom});
                MDNode *sm = MDNode::get(c, {MDString::get(c, "dhd.mem"), dom});
                list_ps2 = MDNode::get(c, {sp});
                list_mem = MDNode::get(c, {sm});
            }
        }
        anchors.clear();
        for (auto &[f, n] : made) { if (ps2_base) test_the_base(n); convert(m, n, n->getArg(0), made); }
        for (Function *f : bodies) if (refused.count(f)) f->deleteBody();
        for (Function *f : bodies) { f->setComdat(nullptr); f->setLinkage(GlobalValue::ExternalLinkage); }
        for (bool again = true; again;) {
            again = false;
            for (GlobalVariable *&g : data) if (g && (g->removeDeadConstantUsers(), g->use_empty())) { g->eraseFromParent(); g = nullptr; again = true; }
        }
        for (Function *f : bodies) if (f->use_empty()) f->eraseFromParent();
        if (auto *flags = m.getModuleFlagsMetadata()) flags->eraseFromParent();
        const DataLayout arm("e-m:e-p:32:32-Fi8-i64:64-v128:64:128-a:0:32-n32-S64");
        keep_layout(m, arm);
        /* the game writes over some of its string literals, and the console's read-only pages do not take that */
        for (GlobalVariable &g : m.globals()) if (g.isConstant() && g.hasInitializer()) g.setSection(".data.own");
        /* the port's C reads files and packets at any address: ldr can, ldrd, ldm and vldr can not */
        if (StringRef(unit).starts_with("port/")) for (Function &f : m) for (Instruction &i : instructions(f)) {
            if (auto *l = dyn_cast<LoadInst>(&i)) { if (!l->isAtomic() && !isa<AllocaInst>(getUnderlyingObject(l->getPointerOperand(), 0))) l->setAlignment(Align(1)); }
            else if (auto *s = dyn_cast<StoreInst>(&i)) { if (!s->isAtomic() && !isa<AllocaInst>(getUnderlyingObject(s->getPointerOperand(), 0))) s->setAlignment(Align(1)); }
            else if (auto *c = dyn_cast<MemIntrinsic>(&i)) {
                if (!isa<AllocaInst>(getUnderlyingObject(c->getRawDest(), 0))) c->setDestAlignment(Align(1));
                if (auto *t = dyn_cast<MemTransferInst>(c))
                    if (!isa<AllocaInst>(getUnderlyingObject(t->getRawSource(), 0))) t->setSourceAlignment(Align(1));
            }
        }
        m.setTargetTriple(Triple("thumbv7a-none-unknown-eabihf"));
        m.setDataLayout(arm);
        return PreservedAnalyses::none();
    }
};
}

extern "C" PassPluginLibraryInfo llvmGetPassPluginInfo()
{
    return {LLVM_PLUGIN_API_VERSION, "dhd-arm", "1", [](PassBuilder &b) {
        b.registerPipelineParsingCallback([](StringRef name, ModulePassManager &m, ArrayRef<PassBuilder::PipelineElement>) {
            if (name != "dhd-arm") return false;
            m.addPass(ArmPass()); return true; });
    }};
}
