-- Mega-Cart for the VIC-20 (T350). A VHDL rewrite of megacart.v of VIC20_MiSTer
--   Copyright (c) 2021 by Alastair M. Robinson
--   Modified for MiSTer (c) 2022 Alexey Melnikov
--   GNU General Public License, version 2 or (at your option) any later version.
--   This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
--   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
-- with the behaviour of VICE's src/vic20/cart/megacart.c (Daniel Kahlin, GPL v2 or later) where the two differ:
--   - the battery memory's enable is set by a power-up (pwr_clr) and by a write to $9D80 only; a reset (reset_n) leaves it (MiSTer clears it
--     with every reset). A disabled battery memory neither answers nor takes a write.
--   - $2000-$7FFF with the low half in RAM mode and the high half in ROM mode answers nothing (MiSTer reads the RAM there).
--   - a register write happens once per CPU cycle (cena), not once per clock.
-- After a power-up and after a reset (bank_ena = 0) both banks read as $7F, so $A000 shows bank $7F of the HIGH half (VICE and MiSTer agree).
-- The bank registers survive a reset (both); a soft reset ($9E00 and up with A9 set) toggles bank_ena and resets the machine.
-- No state of a previous cartridge survives pwr_clr: the registers are zero, the banks are off, the battery memory is enabled.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity megacart is
  port (
    clk        : in  std_logic;
    reset_n    : in  std_logic;                       -- low: a reset of the machine other than the cartridge's own soft reset
    pwr_clr    : in  std_logic;                       -- one clock: the cartridge was taken out and put in (a power cycle)
    cena       : in  std_logic;                       -- one clock per CPU cycle: the bus values are the cycle's
    vic_addr   : in  std_logic_vector(15 downto 0);
    vic_wr_n   : in  std_logic;                       -- low: the CPU writes
    vic_io2    : in  std_logic;
    vic_io3    : in  std_logic;
    vic_blk123 : in  std_logic;
    vic_blk5   : in  std_logic;
    vic_ram123 : in  std_logic;
    vic_data   : in  std_logic_vector(7 downto 0);
    rom_en     : out std_logic;                       -- the access reads the image at rom_addr
    rom_addr   : out std_logic_vector(20 downto 0);   -- byte offset in the image: the high half is the upper 1 MB
    ram_en     : out std_logic;                       -- the cartridge RAM answers (a read) or takes (a write, with ram_wr) the access
    ram_wr     : out std_logic;                       -- the RAM is writable (bit 6 of the high bank)
    nv_en      : out std_logic;                       -- the battery memory answers or takes the access ($0400-$0FFF, $9800-$9FFF)
    soft_reset : out std_logic
  );
end entity;

architecture rtl of megacart is
  signal bank_ena  : std_logic := '0';
  signal bank_high : std_logic_vector(7 downto 0) := (others => '0');
  signal bank_low  : std_logic_vector(7 downto 0) := (others => '0');
  signal nv_on     : std_logic := '1';
  signal eff_high, eff_low : std_logic_vector(6 downto 0);
  signal ram_low, ram_high : std_logic;
  signal blk5_rom_hi, blk5_rom_lo, blk123_rom : std_logic;
begin
  eff_high <= bank_high(6 downto 0) when bank_ena = '1' else "1111111";
  eff_low  <= bank_low(6 downto 0)  when bank_ena = '1' else "1111111";
  ram_high <= bank_ena and bank_high(7);
  ram_low  <= bank_ena and bank_low(7);

  blk5_rom_hi <= vic_blk5 and not ram_high;
  blk5_rom_lo <= vic_blk5 and ram_high and not ram_low;
  blk123_rom  <= vic_blk123 and not ram_low;
  rom_en   <= blk5_rom_hi or blk5_rom_lo or blk123_rom;
  rom_addr <= ('1' & eff_high & vic_addr(12 downto 0)) when blk5_rom_hi = '1' else ('0' & eff_low & vic_addr(12 downto 0));
  ram_en   <= (vic_blk5 or vic_blk123) and ram_low and ram_high;
  ram_wr   <= bank_high(6);
  nv_en    <= nv_on and (vic_ram123 or vic_io2 or vic_io3);

  process (clk)
  begin
    if rising_edge(clk) then
      soft_reset <= '0';
      if pwr_clr = '1' then
        bank_ena <= '0'; bank_high <= (others => '0'); bank_low <= (others => '0'); nv_on <= '1';
      elsif reset_n = '0' then
        bank_ena <= '0';
      elsif cena = '1' and vic_io3 = '1' and vic_wr_n = '0' then
        if vic_addr(7) = '1' then bank_high <= vic_data; end if;
        if vic_addr(8) = '1' then bank_low <= vic_data; end if;
        if vic_addr(8) = '1' and vic_addr(7) = '1' then nv_on <= not vic_data(0); end if;
        if vic_addr(9) = '1' then
          soft_reset <= '1';
          bank_ena <= not bank_ena;
        end if;
      end if;
    end if;
  end process;
end architecture;
