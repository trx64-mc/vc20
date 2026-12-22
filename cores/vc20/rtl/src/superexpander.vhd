-- Super Expander for the VIC-20 (T350). Written for this project (TREX) from the behaviour of VICE's src/vic20/cart/superexpander.c (GPL v2 or later); no code of it is used.
-- 4 KB ROM in block 5 ($A000-$AFFF, mirrored in $B000-$BFFF) and 3 KB RAM at $0400-$0FFF (the machine's RAM123 array: ram3k takes it whatever the memory expansion says).
-- The other blocks stay as the memory expansion has them.
library ieee;
use ieee.std_logic_1164.all;

entity superexpander is
  port (
    en       : in  std_logic;
    bus_addr : in  std_logic_vector(15 downto 0);
    sel_blk5 : in  std_logic;
    rom      : out std_logic;
    addr     : out std_logic_vector(20 downto 0);
    ram3k    : out std_logic
  );
end entity;

architecture rtl of superexpander is
begin
  rom   <= en and sel_blk5;
  addr  <= "000000000" & bus_addr(11 downto 0);
  ram3k <= en;
end architecture;
