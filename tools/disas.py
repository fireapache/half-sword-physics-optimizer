"""Disassemble an RVA range: python dis.py <exe> <rva_hex> <size>"""
import sys
import capstone.x86
import pe_xref as px
pe, data = px.load(sys.argv[1])
base = pe.OPTIONAL_HEADER.ImageBase
for i in px.disasm(pe, data, int(sys.argv[2], 16), int(sys.argv[3], 0)):
	extra = ""
	if "rip +" in i.op_str or "rip -" in i.op_str:
		for op in i.operands:
			if op.type == 3 and op.mem.base == capstone.x86.X86_REG_RIP:  # x86 rip
				extra = f"   ; -> rva {i.address - base + i.size + op.mem.disp:#x}"
	print(f"{i.address - base:#010x}: {i.mnemonic} {i.op_str}{extra}")
