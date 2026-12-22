-- Behr Bonz for the VIC-20 (T350). Written for this project (TREX) from the behaviour of VICE's src/vic20/cart/behrbonz.c (GPL v2 or later); no code of it is used.
-- 2 MB image, 128 banks of 16 KB. The first write to I/O-3 ($9C00-$9FFF, any address) sets the bank (low 7 bits of the value) and resets the CPU; later writes do
-- nothing until a power cycle or the machine's reset key (reset_n low) brings the bank back to 0 and the write once again. The bank survives the cartridge's own reset.
-- Blocks 1, 2, 3 and 5 are the cartridge's: blocks 1 and 3 show the second 8 KB of the bank, blocks 2 and 5 the first 8 KB. RAM123 and I/O-2 are not.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity behrbonz is
  port (
    clk        : in  std_logic;
    en         : in  std_logic;
    reset_n    : in  std_logic;
    pwr_clr    : in  std_logic;
    cena       : in  std_logic;
    bus_addr   : in  std_logic_vector(15 downto 0);
    bus_wr_n   : in  std_logic;
    bus_data   : in  std_logic_vector(7 downto 0);
    sel_io3    : in  std_logic;
    sel_blk123 : in  std_logic;
    sel_blk5   : in  std_logic;
    rom        : out std_logic;
    addr       : out std_logic_vector(20 downto 0);
    soft_reset : out std_logic
  );
end entity;

architecture rtl of behrbonz is
  signal bank       : unsigned(6 downto 0) := (others => '0');
  signal write_once : std_logic := '1';
  signal second     : std_logic;
begin
  -- blocks 1 and 3 ($2000, $6000: address bit 13 is set) show the second half of the bank, block 2 ($4000: it is clear) and block 5 the first
  second <= sel_blk123 and bus_addr(13);
  rom  <= en and (sel_blk123 or sel_blk5);
  addr <= std_logic_vector(bank) & second & bus_addr(12 downto 0);

  process (clk)
  begin
    if rising_edge(clk) then
      soft_reset <= '0';
      if pwr_clr = '1' or reset_n = '0' then
        bank <= (others => '0'); write_once <= '1';
      elsif cena = '1' and en = '1' and sel_io3 = '1' and bus_wr_n = '0' and write_once = '1' then
        bank <= unsigned(bus_data(6 downto 0));
        write_once <= '0';
        soft_reset <= '1';
      end if;
    end if;
  end process;
end architecture;
