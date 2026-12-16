-- SPDX-License-Identifier: ESA-PL-2.5
-- Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>

local M = {}

local UNITS = 4
local BLOCKS_PER_CHIP = 4096
local PAGES_PER_BLOCK = 64
local PAGE_SIZE = 4096
local PAGE_WORDS = 1024
local PAGE_OFFSET_BITS = 13
local BAD_BLOCK_BYTE = 4096
local BLOCK_VALID = 0xffffffff

local MEM_SRAM_FLASH_ACTIVE = 0x00000100
local MEM_WRITE_PROTECT_OFF = 0x00000001
local MEM_WRITE_PROTECT_ON = 0xfffffffe
local MEM_FLASH_READY = 0x00000002
local MEM_FLASH_EMPTY = 0x00000004
local EDAC_FAIL = 0x00000001

local CMD_READ_SEQ_1 = 0x00000000
local CMD_READ_SEQ_2 = 0x30303030
local CMD_BLOCK_ERASE_SEQ_1 = 0x60606060
local CMD_BLOCK_ERASE_SEQ_2 = 0xd0d0d0d0
local CMD_PAGE_PROGRAM_SEQ_1 = 0x80808080
local CMD_PAGE_PROGRAM_SEQ_2 = 0x10101010
local CMD_READ_STATUS = 0x70707070
local STATUS_FAIL = 0x01010101

local register_names = {
	"mem_ctrl",
	"flash_cmd",
	"flash_addr",
	"flash_status",
	"flash_data",
}

local registers = {
	mem_ctrl = 0x20000200,
	flash_cmd = 0x20001100,
	flash_addr = 0x20001200,
	flash_status = 0x20001300,
	flash_data = 0x01fffff0,
}

local function is_integer(value)
	return type(value) == "number" and value == math.floor(value)
end

local function validate_address(name, value)
	if not is_integer(value) or value < 0 or value > 0xfffffff0 or value % 4 ~= 0 then
		error(string.format("invalid %s register address %s", name, tostring(value)), 0)
	end

	return value
end

local function validate_unit(unit)
	if not is_integer(unit) or unit < 0 or unit >= UNITS then
		error("invalid flash unit " .. tostring(unit), 0)
	end

	return unit
end

local function validate_block(block)
	if not is_integer(block) or block < 0 or block >= BLOCKS_PER_CHIP then
		error("invalid flash block " .. tostring(block), 0)
	end

	return block
end

local function validate_page(page)
	if not is_integer(page) or page < 0 or page >= PAGES_PER_BLOCK then
		error("invalid flash page " .. tostring(page), 0)
	end

	return page
end

local function read32(address)
	local values, err = uv.mem(address, 1, 32)

	if type(values) ~= "table" then
		error(string.format("cannot read register 0x%08x: %s", address, tostring(err)), 0)
	end

	return values[1] & 0xffffffff
end

local function write32(address, value)
	local written, err = uv.wmem(address, {value & 0xffffffff}, 32)

	if written ~= 1 then
		error(string.format("cannot write register 0x%08x: %s", address, tostring(err)), 0)
	end
end

local function mem_status()
	return read32(registers.mem_ctrl + 4)
end

local function mem_edac()
	return read32(registers.mem_ctrl + 12)
end

local function mem_ctrl_write(value)
	write32(registers.mem_ctrl, value)
end

local function write_protect(protect)
	local value = mem_status()

	if protect then
		value = value & MEM_WRITE_PROTECT_ON
	else
		value = value | MEM_WRITE_PROTECT_OFF
	end

	mem_ctrl_write(value)
end

local function wait_ready()
	while (mem_status() & MEM_FLASH_READY) == 0 do
	end
end

local function set_cmd(unit, cmd)
	write32(registers.flash_cmd + unit * 4, cmd)
	wait_ready()
end

local function write_addr_byte(unit, byte)
	local value = byte & 0xff

	value = value | (value << 8) | (value << 16) | (value << 24)
	write32(registers.flash_addr + unit * 4, value)
end

local function set_column(unit, address)
	write_addr_byte(unit, address & 0xff)
	write_addr_byte(unit, (address >> 8) & 0x1f)
end

local function set_row(unit, address)
	write_addr_byte(unit, (address >> 13) & 0xff)
	write_addr_byte(unit, (address >> 21) & 0xff)
	write_addr_byte(unit, (address >> 29) & 0x03)
end

local function set_addr(unit, address)
	set_column(unit, address)
	set_row(unit, address)
end

local function gen_phys_addr(block, page, offset)
	local address = (page + block * PAGES_PER_BLOCK) << PAGE_OFFSET_BITS

	return (address | (offset & (PAGE_SIZE - 1))) & 0xffffffff
end

local function read_word(unit)
	return read32(registers.flash_data + unit * 4)
end

local function write_word(unit, word)
	write32(registers.flash_data + unit * 4, word)
end

local function read_status(unit)
	return read32(registers.flash_status + unit * 4)
end

local function program_read(unit, block, page, offset)
	set_cmd(unit, CMD_READ_SEQ_1)
	set_addr(unit, gen_phys_addr(block, page, offset))
	set_cmd(unit, CMD_READ_SEQ_2)
end

local function block_valid(unit, block)
	for page = 0, 1 do
		program_read(unit, block, page, BAD_BLOCK_BYTE)

		if read_status(unit) ~= BLOCK_VALID then
			return false
		end

		if (mem_status() & MEM_FLASH_EMPTY) == 0 then
			return false
		end
	end

	return true
end

local function mark_bad(unit, block)
	for page = 0, 1 do
		local address = gen_phys_addr(block, page, BAD_BLOCK_BYTE)

		write_protect(false)
		set_cmd(unit, CMD_PAGE_PROGRAM_SEQ_1)
		set_addr(unit, address)
		write_word(unit, 0)
		set_cmd(unit, CMD_PAGE_PROGRAM_SEQ_2)
		write_protect(true)
	end
end

function M.configure(options)
	local copy = {}

	if options == nil then
		for _, name in ipairs(register_names) do
			copy[name] = registers[name]
		end

		return copy
	end

	if type(options) ~= "table" then
		error("expected a table of register addresses", 0)
	end

	local updates = {}

	for name, value in pairs(options) do
		if type(name) ~= "string" or registers[name] == nil then
			error("unknown register " .. tostring(name), 0)
		end

		updates[name] = validate_address(name, value)
	end

	for name, value in pairs(updates) do
		registers[name] = value
	end

	for _, name in ipairs(register_names) do
		copy[name] = registers[name]
	end

	return copy
end

function M.init()
	mem_ctrl_write(mem_status() | MEM_SRAM_FLASH_ACTIVE)
	write_protect(true)

	return true
end

function M.mem_status()
	return mem_status()
end

function M.mem_edac()
	return mem_edac()
end

function M.read_word(unit)
	validate_unit(unit)

	return read_word(unit)
end

function M.write_word(unit, word)
	validate_unit(unit)
	if not is_integer(word) or word < 0 or word > 0xffffffff then
		error("invalid flash word " .. tostring(word), 0)
	end

	write_word(unit, word)

	return true
end

function M.read_status(unit)
	validate_unit(unit)

	return read_status(unit)
end

function M.block_valid(unit, block)
	validate_unit(unit)
	validate_block(block)

	return block_valid(unit, block)
end

function M.is_bad_block(unit, block)
	return not M.block_valid(unit, block)
end

function M.read_page(unit, block, page)
	validate_unit(unit)
	validate_block(block)
	validate_page(page)

	program_read(unit, block, page, 0)

	local words = {}

	for i = 1, PAGE_WORDS do
		words[i] = read_word(unit)
	end

	return words
end

function M.write_page(unit, block, page, words)
	validate_unit(unit)
	validate_block(block)
	validate_page(page)

	if type(words) ~= "table" or #words ~= PAGE_WORDS then
		return nil, string.format("expected a table of %d words", PAGE_WORDS)
	end

	for i = 1, PAGE_WORDS do
		local word = words[i]

		if not is_integer(word) or word < 0 or word > 0xffffffff then
			return nil, string.format("invalid word at index %d", i)
		end
	end

	write_protect(false)
	set_cmd(unit, CMD_PAGE_PROGRAM_SEQ_1)
	set_addr(unit, gen_phys_addr(block, page, 0))

	for i = 1, PAGE_WORDS do
		write_word(unit, words[i])
	end

	set_cmd(unit, CMD_PAGE_PROGRAM_SEQ_2)
	write_protect(true)
	set_cmd(unit, CMD_READ_STATUS)

	local status = read_status(unit)

	if (status & STATUS_FAIL) ~= 0 then
		mark_bad(unit, block)

		return nil, "page program failed"
	end

	if (mem_edac() & EDAC_FAIL) ~= 0 then
		mark_bad(unit, block)

		return nil, "EDAC failure"
	end

	return true
end

function M.erase_block(unit, block)
	validate_unit(unit)
	validate_block(block)

	if not block_valid(unit, block) then
		return nil, "block is not valid"
	end

	write_protect(false)
	set_cmd(unit, CMD_BLOCK_ERASE_SEQ_1)
	set_row(unit, gen_phys_addr(block, 0, 0))
	set_cmd(unit, CMD_BLOCK_ERASE_SEQ_2)
	write_protect(true)
	set_cmd(unit, CMD_READ_STATUS)

	local status = read_status(unit)

	if (status & STATUS_FAIL) ~= 0 then
		mark_bad(unit, block)

		return nil, "block erase failed"
	end

	if (mem_edac() & EDAC_FAIL) ~= 0 then
		mark_bad(unit, block)

		return nil, "EDAC failure"
	end

	return true
end

M.PAGE_SIZE = PAGE_SIZE
M.PAGE_WORDS = PAGE_WORDS
M.BLOCKS_PER_CHIP = BLOCKS_PER_CHIP
M.PAGES_PER_BLOCK = PAGES_PER_BLOCK
M.UNITS = UNITS

local function parse_integer(text, what)
	local value = tonumber(text)

	if value == nil or not is_integer(value) then
		error(string.format("invalid %s \"%s\"", what, tostring(text)), 0)
	end

	return value
end

local function handler(command, args)
	local subcommand = args[1]

	if subcommand == nil or subcommand == "help" then
		print("usage: iwf_flash configure [<name> <address> ...]")
		print("       iwf_flash init")
		print("       iwf_flash status <unit>")
		print("       iwf_flash valid <unit> <block>")
		print("       iwf_flash erase <unit> <block>")
		print("       iwf_flash read <unit> <block> <page>")
		print("       iwf_flash write <unit> <block> <page> <source_address>")
		return
	end

	if subcommand == "configure" then
		if #args == 1 then
			local config = M.configure()

			for _, name in ipairs(register_names) do
				print(string.format("%s 0x%08x", name, config[name]))
			end

			return
		end

		if (#args - 1) % 2 ~= 0 then
			error("iwf_flash: configure expects register address pairs", 0)
		end

		local changes = {}

		for i = 2, #args, 2 do
			local name = args[i]
			local address = parse_integer(args[i + 1], "register address")

			if registers[name] == nil then
				error("iwf_flash: unknown register " .. tostring(name), 0)
			end

			changes[name] = address
		end

		M.configure(changes)

		return
	end

	if subcommand == "init" then
		if #args ~= 1 then
			error("iwf_flash: init takes no arguments", 0)
		end

		M.init()
		return
	end

	if subcommand == "status" then
		if #args ~= 2 then
			error("iwf_flash: status expects a unit", 0)
		end

		local unit = parse_integer(args[2], "unit")

		validate_unit(unit)
		print(string.format("mem_status 0x%08x\nmem_edac 0x%08x\nflash_status 0x%08x",
				   M.mem_status(), M.mem_edac(), M.read_status(unit)))
		return
	end

	if subcommand == "valid" then
		if #args ~= 3 then
			error("iwf_flash: valid expects a unit and a block", 0)
		end

		local unit = parse_integer(args[2], "unit")
		local block = parse_integer(args[3], "block")

		if M.block_valid(unit, block) then
			print("valid")
		else
			print("invalid")
		end

		return
	end

	if subcommand == "erase" then
		if #args ~= 3 then
			error("iwf_flash: erase expects a unit and a block", 0)
		end

		local ok, err = M.erase_block(parse_integer(args[2], "unit"),
					      parse_integer(args[3], "block"))

		if not ok then
			error("iwf_flash: " .. tostring(err), 0)
		end

		return
	end

	if subcommand == "read" then
		if #args ~= 4 then
			error("iwf_flash: read expects a unit, a block and a page", 0)
		end

		local words = M.read_page(parse_integer(args[2], "unit"),
					  parse_integer(args[3], "block"),
					  parse_integer(args[4], "page"))

		for i = 1, #words, 8 do
			local parts = {}

			for j = i, math.min(i + 7, #words) do
				parts[#parts + 1] = string.format("%08x", words[j])
			end

			print(table.concat(parts, " "))
		end

		return
	end

	if subcommand == "write" then
		if #args ~= 5 then
			error("iwf_flash: write expects a unit, a block, a page and a source address", 0)
		end

		local unit = parse_integer(args[2], "unit")
		local block = parse_integer(args[3], "block")
		local page = parse_integer(args[4], "page")
		local source = parse_integer(args[5], "source address")
		local words, err = uv.mem(source, PAGE_WORDS, 32)

		if type(words) ~= "table" then
			error("iwf_flash: cannot read source memory: " .. tostring(err), 0)
		end

		local ok, write_err = M.write_page(unit, block, page, words)

		if not ok then
			error("iwf_flash: " .. tostring(write_err), 0)
		end

		return
	end

	error("iwf_flash: unknown subcommand \"" .. tostring(subcommand) .. "\"", 0)
end

local ok, err = uv.register_command("iwf_flash", handler)
if not ok then
	error(err, 0)
end

iwf_flash = M
