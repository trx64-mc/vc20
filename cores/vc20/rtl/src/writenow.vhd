-- Write Now for the VIC-20 (T350). Written for this project (TREX) from the behaviour of VICE's src/vic20/cart/writenow.c (GPL v2 or later); no code of it is used.
-- 8 KB ROM in block 5 ($A000-$BFFF); in addition the ROM's offset $1800-$1BFF (the next to last KB) shows at I/O-2 ($9800-$9BFF). Reads only; the rest stays.
library ieee;
use ieee.std_logic_1164.all;

entity writenow is
  port (
    en       : in  std_logic;
    bus_addr : in  std_logic_vector(15 downto 0);
    sel_io2  : in  std_logic;
    sel_blk5 : in  std_logic;
    rom      : out std_logic;
    addr     : out std_logic_vector(20 downto 0)
  );
end entity;

architecture rtl of writenow is
begin
  rom  <= en and (sel_blk5 or sel_io2);
  addr <= "00000000" & "11" & "0" & bus_addr(9 downto 0) when sel_io2 = '1' else "00000000" & bus_addr(12 downto 0);
end architecture;
