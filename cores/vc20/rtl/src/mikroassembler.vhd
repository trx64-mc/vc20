-- Mikro Assembler for the VIC-20 (T350). Written for this project (TREX) from the behaviour of VICE's src/vic20/cart/mikroassembler.c (GPL v2 or later); no code of it is used.
-- 8 KB image: its first 4 KB show in block 3 ($6000-$6FFF, mirrored in $7000-$7FFF), its second 4 KB in block 5 ($A000-$AFFF, mirrored in $B000-$BFFF); 3 KB RAM at $0400-$0FFF
-- (ram3k). Blocks 1 and 2 stay as the memory expansion has them.
library ieee;
use ieee.std_logic_1164.all;

entity mikroassembler is
  port (
    en         : in  std_logic;
    bus_addr   : in  std_logic_vector(15 downto 0);
    sel_blk123 : in  std_logic;
    sel_blk5   : in  std_logic;
    rom        : out std_logic;
    addr       : out std_logic_vector(20 downto 0);
    ram3k      : out std_logic
  );
end entity;

architecture rtl of mikroassembler is
  signal blk3 : std_logic;
begin
  blk3  <= sel_blk123 when bus_addr(14 downto 13) = "11" else '0';
  rom   <= en and (blk3 or sel_blk5);
  addr  <= "00000000" & sel_blk5 & bus_addr(11 downto 0);
  ram3k <= en;
end architecture;
