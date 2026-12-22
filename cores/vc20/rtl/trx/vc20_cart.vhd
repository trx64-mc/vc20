-- TRX VC-20 core (T350): the cartridge slot. Written for this project (TREX), no upstream code.
-- One common port to the machine and one to the DDR2; a cartridge type is a small module that turns the machine's address into an image address or a
-- RAM / battery memory selection (megacart.vhd is the first). The type is the register CART_TYPE (the numbers of VICE's .crt header: 1 Mega-Cart, 2 Behr Bonz,
-- 3 Vic Flash Plugin, 4 UltiMem, 5 Final Expansion 3, 6 Rabbit, 7 Super Expander, 8 Mikro Assembler, 9 Write Now, 10 Minimon); the types built are 0 (plain), 1, 2, 6, 7, 8, 9 and 10; a type that is not built here
-- leaves the slot empty (cart_act = 0), the app does not offer it.
-- The machine side (vic20.vhd): the CPU's bus (address, R/W, data, the block and I/O selects, one clock per CPU cycle) in; out: which access reads the image
-- (rom, with the byte), which one the cartridge's RAM or battery memory takes (ram, ramwr, nv: the arrays of the machine serve them), the cartridge's reset.
-- `hold` is high while the image byte is not there: the caller takes the machine's clock enable away (vc20_core.vhd).
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity vc20_cart is
  port (
    clk        : in  std_logic;                       -- sys_clk
    cart_en    : in  std_logic;                       -- CART_CTRL b0: a cartridge is in the slot
    cart_type  : in  std_logic_vector(7 downto 0);
    cart_map   : in  std_logic_vector(7 downto 0);    -- the plain type: b0 $2000, b1 $4000, b2 $6000, b3 $A000 (8 KB each, at 0, 8 KB, 16 KB, 24 KB of the image)
    pwr_clr    : in  std_logic;                       -- one clock: the cartridge was taken out or put in (a power cycle of it)
    btn_rst_n  : in  std_logic;                       -- low: the machine is reset by anything but the cartridge's own reset
    cena       : in  std_logic;
    bus_addr   : in  std_logic_vector(15 downto 0);
    bus_wr_n   : in  std_logic;
    bus_data   : in  std_logic_vector(7 downto 0);
    sel_io2    : in  std_logic;
    sel_io3    : in  std_logic;
    sel_blk123 : in  std_logic;
    sel_blk5   : in  std_logic;
    sel_ram123 : in  std_logic;
    ram3k      : out std_logic;                       -- the cartridge's 3 KB RAM at $0400-$0FFF (Super Expander, Mikro Assembler): the machine's RAM123 array answers whatever the memory expansion says
    act        : out std_logic;                       -- the cartridge takes over the memory expansion (the Mega-Cart); a plain image does not
    rom        : out std_logic;
    rom_byte   : out std_logic_vector(7 downto 0);
    ram        : out std_logic;
    ramwr      : out std_logic;
    nv         : out std_logic;
    soft_reset : out std_logic;
    hold       : out std_logic;
    st_miss    : out std_logic_vector(15 downto 0);
    st_hold    : out std_logic_vector(15 downto 0);
    ui_clk     : in  std_logic;
    ui_rst     : in  std_logic;
    c_addr     : out std_logic_vector(26 downto 0);
    c_cmd      : out std_logic_vector(2 downto 0);
    c_en       : out std_logic;
    c_rdy      : in  std_logic;
    c_rd_data  : in  std_logic_vector(127 downto 0);
    c_rd_valid : in  std_logic
  );
end entity;

architecture rtl of vc20_cart is
  function gate (v : std_logic_vector(20 downto 0); e : std_logic) return std_logic_vector is
  begin
    if e = '1' then return v; end if;
    return (v'range => '0');
  end function;
  signal is_mega   : std_logic;
  signal mc_rom, mc_ram, mc_ramwr, mc_nv, mc_soft : std_logic;
  signal mc_addr   : std_logic_vector(20 downto 0);
  signal img_rd    : std_logic;
  signal img_addr  : std_logic_vector(20 downto 0);
  signal cm_hold   : std_logic;
  signal cm_byte   : std_logic_vector(7 downto 0);
  signal is_plain, plain_rom : std_logic;
  signal plain_addr : std_logic_vector(20 downto 0);
  signal plain_idx : std_logic_vector(1 downto 0);
  -- the types of a plain ROM kind: one module each, an enable from the register CART_TYPE, the image address and a read select
  signal en_bb, en_rb, en_mm, en_se, en_ma, en_wn : std_logic;
  signal bb_rom, rb_rom, mm_rom, se_rom, ma_rom, wn_rom, bb_soft, se_ram, ma_ram : std_logic;
  signal bb_addr, rb_addr, mm_addr, se_addr, ma_addr, wn_addr : std_logic_vector(20 downto 0);
begin
  is_mega <= '1' when cart_en = '1' and cart_type = x"01" else '0';
  act <= is_mega;

  mega : entity work.megacart
    port map (clk => clk, reset_n => btn_rst_n, pwr_clr => pwr_clr, cena => cena,
              vic_addr => bus_addr, vic_wr_n => bus_wr_n, vic_io2 => sel_io2, vic_io3 => sel_io3,
              vic_blk123 => sel_blk123, vic_blk5 => sel_blk5, vic_ram123 => sel_ram123, vic_data => bus_data,
              rom_en => mc_rom, rom_addr => mc_addr, ram_en => mc_ram, ram_wr => mc_ramwr, nv_en => mc_nv,
              soft_reset => mc_soft);

  -- the plain type (VICE's generic cartridge, .crt type 0): up to four 8 KB blocks of the image shown at $2000, $4000, $6000 and $A000, the memory expansion stays
  is_plain <= '1' when cart_en = '1' and cart_type = x"00" else '0';
  plain_idx <= std_logic_vector(unsigned(bus_addr(14 downto 13)) - 1) when sel_blk123 = '1' else "11";
  plain_rom <= is_plain and ((sel_blk123 and cart_map(to_integer(unsigned(plain_idx)))) or (sel_blk5 and cart_map(3)));
  plain_addr <= "000000" & plain_idx & bus_addr(12 downto 0);

  en_bb <= '1' when cart_en = '1' and cart_type = x"02" else '0';
  en_rb <= '1' when cart_en = '1' and cart_type = x"06" else '0';
  en_se <= '1' when cart_en = '1' and cart_type = x"07" else '0';
  en_ma <= '1' when cart_en = '1' and cart_type = x"08" else '0';
  en_wn <= '1' when cart_en = '1' and cart_type = x"09" else '0';
  en_mm <= '1' when cart_en = '1' and cart_type = x"0A" else '0';

  behr : entity work.behrbonz
    port map (clk => clk, en => en_bb, reset_n => btn_rst_n, pwr_clr => pwr_clr, cena => cena, bus_addr => bus_addr, bus_wr_n => bus_wr_n, bus_data => bus_data,
              sel_io3 => sel_io3, sel_blk123 => sel_blk123, sel_blk5 => sel_blk5, rom => bb_rom, addr => bb_addr, soft_reset => bb_soft);
  rabbit : entity work.rabbit
    port map (en => en_rb, bus_addr => bus_addr, sel_io2 => sel_io2, sel_io3 => sel_io3, rom => rb_rom, addr => rb_addr);
  minimon : entity work.minimon
    port map (en => en_mm, bus_addr => bus_addr, sel_io2 => sel_io2, sel_io3 => sel_io3, rom => mm_rom, addr => mm_addr);
  superexp : entity work.superexpander
    port map (en => en_se, bus_addr => bus_addr, sel_blk5 => sel_blk5, rom => se_rom, addr => se_addr, ram3k => se_ram);
  mikro : entity work.mikroassembler
    port map (en => en_ma, bus_addr => bus_addr, sel_blk123 => sel_blk123, sel_blk5 => sel_blk5, rom => ma_rom, addr => ma_addr, ram3k => ma_ram);
  writenow : entity work.writenow
    port map (en => en_wn, bus_addr => bus_addr, sel_io2 => sel_io2, sel_blk5 => sel_blk5, rom => wn_rom, addr => wn_addr);

  -- the common DDR2 side: the type's image address (the modules are enabled one at a time, so the addresses are or-ed)
  img_rd   <= (mc_rom and is_mega) or plain_rom or bb_rom or rb_rom or mm_rom or se_rom or ma_rom or wn_rom;
  img_addr <= mc_addr when is_mega = '1' else plain_addr when is_plain = '1' else
              gate(bb_addr, en_bb) or gate(rb_addr, en_rb) or gate(mm_addr, en_mm) or gate(se_addr, en_se) or gate(ma_addr, en_ma) or gate(wn_addr, en_wn);
  ram3k    <= se_ram or ma_ram;

  mem : entity work.vc20_cartmem
    port map (clk => clk, inval => pwr_clr, rd => img_rd, addr => img_addr, dout => cm_byte, hold => cm_hold,
              st_miss => st_miss, st_hold => st_hold,
              ui_clk => ui_clk, ui_rst => ui_rst, c_addr => c_addr, c_cmd => c_cmd, c_en => c_en, c_rdy => c_rdy,
              c_rd_data => c_rd_data, c_rd_valid => c_rd_valid);

  rom      <= img_rd;
  rom_byte <= cm_byte;
  ram      <= mc_ram and is_mega;
  ramwr    <= mc_ramwr and is_mega;
  nv       <= mc_nv and is_mega;
  soft_reset <= (mc_soft and is_mega) or bb_soft;
  hold     <= cm_hold;
end architecture;
