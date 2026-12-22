-- TRX VC-20 core (T350): the cartridge slot. Written for this project (TREX), no upstream code.
-- One common port to the machine and one to the DDR2; a cartridge type is a small module that turns the machine's address into an image address or a
-- RAM / battery memory selection (megacart.vhd is the first). The type is the register CART_TYPE (the numbers of VICE's .crt header: 1 Mega-Cart, 2 Behr Bonz,
-- 3 Vic Flash Plugin, 4 UltiMem, 5 Final Expansion 3, 6 Rabbit, 7 Super Expander, 8 Mikro Assembler, 9 Write Now, 10 Minimon); a type that is not built here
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
    act        : out std_logic;                       -- the slot has a cartridge of a type built here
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
  signal is_mega   : std_logic;
  signal mc_rom, mc_ram, mc_ramwr, mc_nv, mc_soft : std_logic;
  signal mc_addr   : std_logic_vector(20 downto 0);
  signal img_rd    : std_logic;
  signal img_addr  : std_logic_vector(20 downto 0);
  signal cm_hold   : std_logic;
  signal cm_byte   : std_logic_vector(7 downto 0);
  signal pc_q      : std_logic := '0';
begin
  is_mega <= '1' when cart_en = '1' and cart_type = x"01" else '0';
  act <= is_mega;

  mega : entity work.megacart
    port map (clk => clk, reset_n => btn_rst_n, pwr_clr => pwr_clr, cena => cena,
              vic_addr => bus_addr, vic_wr_n => bus_wr_n, vic_io2 => sel_io2, vic_io3 => sel_io3,
              vic_blk123 => sel_blk123, vic_blk5 => sel_blk5, vic_ram123 => sel_ram123, vic_data => bus_data,
              rom_en => mc_rom, rom_addr => mc_addr, ram_en => mc_ram, ram_wr => mc_ramwr, nv_en => mc_nv,
              soft_reset => mc_soft);

  -- the common DDR2 side: the type's image address
  img_rd   <= mc_rom and is_mega;
  img_addr <= mc_addr;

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
  soft_reset <= mc_soft and is_mega;
  hold     <= cm_hold and is_mega;
end architecture;
