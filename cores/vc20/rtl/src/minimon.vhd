-- Minimon for the VIC-20 (T350). Written for this project (TREX) from the behaviour of VICE's src/vic20/cart/minimon.c (GPL v2 or later); no code of it is used.
-- 2 KB ROM at I/O-2 and I/O-3 as the Rabbit's, with the MON/CART switch on and the PGM switch off (VICE's defaults: the ROM answers, a write goes nowhere). The button is the
-- machine's reset key: VICE's freeze also blanks a block 5 cartridge on the pass-through port for 0.3 s, and this slot has no pass-through port.
library ieee;
use ieee.std_logic_1164.all;

entity minimon is
  port (
    en       : in  std_logic;
    bus_addr : in  std_logic_vector(15 downto 0);
    sel_io2  : in  std_logic;
    sel_io3  : in  std_logic;
    rom      : out std_logic;
    addr     : out std_logic_vector(20 downto 0)
  );
end entity;

architecture rtl of minimon is
begin
  rom  <= en and (sel_io2 or sel_io3);
  addr <= "0000000000" & sel_io3 & bus_addr(9 downto 0);
end architecture;
